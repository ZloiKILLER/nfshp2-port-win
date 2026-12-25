// What one picture tells the card, given to Direct3D 11 at once. The states and bindings it has already are not told again.
#pragma once
#include <array>
#include <map>
#include <memory>
#include <vector>

#include "render/card/commands.h"
#include "render/d3d11/memory.h"
#include "render/d3d11/pipes.h"
#include "render/d3d11/texture_table.h"

namespace render::d3d11 {

class Commands final : public render::Commands {
public:
    // checks: before every draw, whether all that its shaders name is there.
    Commands(Memory &memory, Pipes &pipes, const TextureTable *textures, bool checks);
    void start();                       // nothing is bound, no set is made
    Set keep(SetKind kind, std::span<const Bound> entries);

    using render::Commands::constants;
    using render::Commands::vertices;
    using render::Commands::view;
    void use(render::Image &, Use, bool) override {}    // the system sees to it, and to all waits
    void wait(Wait) override {}
    void begin_pass(const PassInfo &pass) override;
    void end_pass() override;
    void view(float x, float y, float width, float height, float near_depth, float far_depth) override;
    void clip(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height) override;
    void bind(Pipe pipe) override;
    void bind(ComputePipe pipe) override;
    void bind(const Set &set) override;
    void bind(const TextureWindow &window) override;
    void constants(std::span<const std::byte> bytes) override;
    void depth(bool tests, bool writes) override;
    void stencil(bool tests, std::uint8_t value) override;
    void vertices(std::span<const BufferPlace> buffers) override;
    void indices(const BufferPlace &place, bool wide) override;
    void draw(std::uint32_t vertices, std::uint32_t instances, std::uint32_t first_instance) override;
    void draw_indexed(std::uint32_t indices, std::uint32_t first_index, std::int32_t first_vertex, std::uint32_t first_instance) override;
    void draw_commands(const BufferPlace &commands, std::uint32_t count, const BufferPlace &counted) override;
    void dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z) override;
    void dispatch_told(const BufferPlace &groups) override;
    void copy(const render::Buffer &from, std::uint64_t from_at, render::Buffer &to, std::uint64_t to_at, std::uint64_t size) override;
    void copy(const render::Buffer &from, std::uint64_t from_at, render::Image &to) override;
    void copy(render::Image &from, render::Buffer &to) override;
    void copy(render::Image &from, render::Image &to) override;
    void fill(render::Buffer &buffer, std::uint64_t at, std::uint64_t size, std::uint32_t value) override;
    void smaller_levels(render::Image &image, Extent used) override;

private:
    enum Stage : std::uint8_t { kVertex, kFragment, kCompute, kStages };
    struct Seen {                       // by one stage's shaders
        std::array<ID3D11ShaderResourceView *, kReads> reads{};
        std::array<ID3D11SamplerState *, kSamplers> samplers{};
        ID3D11Buffer *uniform = nullptr;
        std::uint64_t known = 0;        // of reads: what a pass or a shader writes from now on the system takes away from those who read it
    };
    void read(Stage stage, std::uint32_t slot, ID3D11ShaderResourceView *view);
    void sample(Stage stage, std::uint32_t slot, ID3D11SamplerState *sampler);
    void uniform(Stage stage, ID3D11Buffer *block);
    ID3D11Buffer *uniform_of(const Bound &bound);
    void forget_reads();
    void bind(const GraphicsPipe &pipe);
    void set_depth_state();
    void ready_to_draw(std::uint32_t first_instance);
    template <class Work>
    void compute(const Work &work);
    void check(const char *name, Stage stage, const ShaderSlots &slots);

    Device &device_;
    Pipes &pipes_;
    const TextureTable *textures_;
    ID3D11DeviceContext &context_;
    bool checks_;

    std::vector<std::vector<Bound>> sets_;
    std::size_t set_count_ = 0;
    std::array<Seen, kStages> seen_;
    std::array<ID3D11UnorderedAccessView *, kWrites> writes_{};
    std::uint32_t write_count_ = 0;

    const GraphicsPipe *pipe_ = nullptr;
    const ComputeCode *code_ = nullptr;
    const char *code_name_ = "";
    bool tests_ = false, writes_depth_ = false, stencils_ = false, depth_stale_ = true;
    std::uint8_t stencil_ = 0;

    ComPtr<ID3D11Buffer> pushed_, first_instance_;
    std::array<std::byte, 128> pushed_now_{};
    std::size_t pushed_size_ = 0;
    std::uint32_t first_instance_now_ = 0;
    struct Block {
        ComPtr<ID3D11Buffer> buffer;
        std::uint64_t size = 0;
        bool taken = false;
    };
    std::vector<Block> blocks_;         // uniform ones, used again picture by picture
    std::map<std::pair<const render::Buffer *, std::uint64_t>, ID3D11Buffer *> uniforms_;
};

} // namespace render::d3d11
