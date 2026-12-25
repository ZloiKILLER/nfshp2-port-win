// A picture being drawn. Two of these take turns, so the processor can be one picture ahead of the card.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "render/d3d11/commands.h"

namespace render::d3d11 {

class DrawnFrame final : public render::DrawnFrame {
public:
    static core::Result<std::unique_ptr<render::DrawnFrame>> create(Memory &memory, Pipes &pipes, const TextureTable &textures, bool checks, std::shared_ptr<BufferPool> pool);

    Answer wait() override;
    render::Commands &begin() override;
    Answer submit(Window *shown_in) override;
    using render::DrawnFrame::set;
    Set set(SetKind kind, std::span<const Bound> entries) override { return recorded_.keep(kind, entries); }
    void mark(const char *name) override;
    const render::Buffer &counted() const override { return *counted_; }

private:
    static constexpr std::size_t kMarks = 64;
    DrawnFrame(Memory &memory, Pipes &pipes, const TextureTable &textures, bool checks, std::shared_ptr<BufferPool> pool)
        : render::DrawnFrame(std::move(pool)), device_(memory.device()), recorded_(memory, pipes, &textures, checks) {}
    void read_times();

    Device &device_;
    Commands recorded_;
    std::shared_ptr<render::Buffer> counted_;
    ComPtr<ID3D11Buffer> counted_back_;
    ComPtr<ID3D11Query> steady_;        // whether the clock ran evenly, and how fast
    std::vector<ComPtr<ID3D11Query>> clock_;
    std::vector<std::string> marks_;
    std::uint64_t sent_ = 0;
    bool pending_ = false;
};

} // namespace render::d3d11
