// A command buffer with the waits between passes worked out: say what a picture is used for next, and the barrier follows from what it
// was used for before.
#pragma once
#include <cstdint>
#include <vector>

#include "render/card/commands.h"
#include "render/vulkan/memory.h"

namespace render::vulkan {

class Pipelines;

class Commands final : public render::Commands {
public:
    explicit Commands(const Pipelines &pipelines) : pipelines_(pipelines) {}
    void start(VkCommandBuffer handle);                 // recording has begun in it
    void flush();                       // the barriers collected so far; before the end too

    // The barrier is collected and goes out with the next pass, dispatch or copy.
    void use(render::Image &image, Use next, bool forget) override;
    void wait(Wait what) override;

    void begin_pass(const PassInfo &pass) override;
    void end_pass() override;
    void view(float x, float y, float width, float height, float near_depth, float far_depth) override;
    using render::Commands::view;
    void clip(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height) override;

    void bind(Pipe pipe) override;
    void bind(ComputePipe pipe) override;
    void bind(const Set &set) override;
    void constants(std::span<const std::byte> bytes) override;
    using render::Commands::constants;
    void depth(bool tests, bool writes) override;
    void stencil(bool tests, std::uint8_t value) override;

    void vertices(std::span<const BufferPlace> buffers) override;
    using render::Commands::vertices;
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
    void change(Image &image, const ImageState &want, bool forget);

    const Pipelines &pipelines_;
    VkCommandBuffer handle_ = VK_NULL_HANDLE;
    std::vector<VkImageMemoryBarrier2> images_;
    std::vector<VkMemoryBarrier2> memory_;
    // what is bound
    VkPipelineLayout layout_ = VK_NULL_HANDLE;          // of the pipe bound last
    VkShaderStageFlags stages_ = 0;     // which its constants are for
    VkPipelineLayout textures_for_ = VK_NULL_HANDLE;    // the texture table is there for pipes of this layout
};

} // namespace render::vulkan
