// The texture table for shaders that see twelve pages at once: a picture is a page of the memory's, a layer in it and a way to read it.
#pragma once
#include <map>
#include <memory>
#include <vector>

#include "render/card/texture_table.h"
#include "render/d3d11/memory.h"

namespace render::d3d11 {

class Copies;

class TextureTable final : public render::TextureTable {
public:
    static core::Result<std::unique_ptr<TextureTable>> create(Memory &memory, Copies &copies, int anisotropy);
    bool place(TextureWindow &window, std::span<std::uint32_t> slots) const override;

    // Of one of a window's numbers, on the drawing thread:
    ID3D11ShaderResourceView *page(std::uint32_t what) const { return memory_.page_view(what >> kSamplerBits); }
    ID3D11SamplerState *sampler(std::uint32_t what) const { return samplers_[what & (kSamplers - 1)].Get(); }

private:
    static constexpr std::uint32_t kSamplerBits = 11, kSamplers = 1u << kSamplerBits;
    static constexpr std::uint32_t kPlaceBits = 4;      // of the number shaders get, the layer above them: shaders/textures.glsl
    struct Entry {
        std::uint32_t what = 0, layer = 0;
    };
    TextureTable(Memory &memory, int anisotropy) : render::TextureTable(anisotropy), memory_(memory), entries_(kRoom), samplers_(kSamplers) {}
    void write(std::uint32_t slot, const Slot &what) override;
    void drop_samplers() override;
    void make(const SamplerKind &kind, std::uint32_t number);

    Memory &memory_;
    std::vector<Entry> entries_;        // both of one size for good: read without the lock
    std::vector<ComPtr<ID3D11SamplerState>> samplers_;
    std::map<SamplerKind, std::uint32_t> numbers_;      // a kind keeps its number
};

} // namespace render::d3d11
