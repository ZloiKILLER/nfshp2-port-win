#include "render/d3d11/texture_table.h"

#include "core/log.h"
#include "render/d3d11/uploader.h"

namespace render::d3d11 {

static_assert(TextureWindow::kPlaces <= 16);

core::Result<std::unique_ptr<TextureTable>> TextureTable::create(Memory &memory, Copies &copies, int anisotropy)
{
    std::unique_ptr<TextureTable> t(new TextureTable(memory, anisotropy));
    if (const auto made = t->add_stand_ins(memory, copies); !made) return core::Error{made.error()};
    return t;
}

void TextureTable::make(const SamplerKind &kind, std::uint32_t number)
{
    D3D11_SAMPLER_DESC desc{};
    const Reading how = reading_of(kind);
    const auto type = [](bool smooth) { return smooth ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT; };
    desc.Filter = anisotropy_of(kind) > 1 ? D3D11_FILTER_ANISOTROPIC
                                          : D3D11_ENCODE_BASIC_FILTER(type(how.smooth_small), type(how.smooth_large), type(how.blend_levels), D3D11_FILTER_REDUCTION_TYPE_STANDARD);
    desc.AddressU = kind.repeats_u ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.AddressV = kind.repeats_v ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.MipLODBias = bias_of(kind);
    desc.MaxAnisotropy = static_cast<UINT>(anisotropy_of(kind));
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    desc.MaxLOD = how.largest_alone ? 0.0f : D3D11_FLOAT32_MAX;
    if (const HRESULT r = memory_.device().device->CreateSamplerState(&desc, samplers_[number].ReleaseAndGetAddressOf()); FAILED(r)) core::log_error("a sampler cannot be made: {}", result_text(r));
}

void TextureTable::write(std::uint32_t slot, const Slot &what)
{
    const auto [it, fresh] = numbers_.try_emplace(what.sampler, static_cast<std::uint32_t>(numbers_.size()));
    if (it->second >= kSamplers) {
        core::log_error("more than {} ways to read a picture", kSamplers);
        it->second = 0;
    } else if (fresh) {
        make(what.sampler, it->second);
    }
    const Image &image = own(*what.image);
    entries_[slot] = {(image.page() ? image.page()->id : 0) << kSamplerBits | it->second, image.layer()};
}

void TextureTable::drop_samplers()
{
    for (const auto &[kind, number] : numbers_) make(kind, number);
}

bool TextureTable::place(TextureWindow &window, std::span<std::uint32_t> slots) const
{
    TextureWindow w = window;
    const auto where = [&](std::uint32_t what) {
        std::uint32_t i = 0;
        while (i < w.count && w.what[i] != what) ++i;
        return i;
    };
    for (const std::uint32_t slot : slots) {
        const std::uint32_t what = entries_[slot].what;
        if (where(what) < w.count) continue;
        if (w.count == TextureWindow::kPlaces) return false;
        w.what[w.count++] = what;
    }
    for (std::uint32_t &slot : slots) slot = where(entries_[slot].what) | entries_[slot].layer << kPlaceBits;
    window = w;
    return true;
}

} // namespace render::d3d11
