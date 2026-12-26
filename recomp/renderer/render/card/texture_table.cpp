#include "render/card/texture_table.h"

#include <algorithm>
#include <string>

#include "render/card/uploader.h"

namespace render {

TextureTable::TextureTable(int anisotropy) : world_{static_cast<float>(std::clamp(anisotropy, 1, 16)), 0} {}

core::Result<bool> TextureTable::add_stand_ins(Memory &memory, Copies &copies)
{
    const std::unique_ptr<Uploader> load = copies.uploader();
    std::array<std::shared_ptr<Image>, 2> pixels;
    const std::array<std::array<std::byte, 4>, 2> colors{{{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}}, {}}};
    for (std::size_t i = 0; i < 2; ++i) {
        auto image = memory.image({.use = ImageUse::sampled | ImageUse::shown | ImageUse::copied_to});
        if (!image) return core::Error{image.error()};
        pixels[i] = *image;
        load->to_image(pixels[i], 0, colors[i]);
    }
    if (const auto loaded = load->finish(); !loaded) return core::Error{loaded.error()};
    if (copies.wait() != Answer::fine) return core::Error{"loading to the card failed"};
    for (std::uint32_t i = 0; i < 2; ++i) {
        const auto slot = add(pixels[i], {});
        if (!slot || *slot != i) return core::Error{"the texture table does not start at its beginning"};
    }
    return true;
}

std::uint32_t TextureTable::free_slot()
{
    if (!free_.empty()) {
        const std::uint32_t slot = free_.back();
        free_.pop_back();
        return slot;
    }
    if (slots_.size() >= kRoom) return kRoom;
    slots_.emplace_back();
    return static_cast<std::uint32_t>(slots_.size() - 1);
}

core::Result<std::uint32_t> TextureTable::add(std::shared_ptr<Image> image, const SamplerKind &sampler)
{
    std::lock_guard hold(lock_);
    const std::uint32_t slot = free_slot();
    if (slot == kRoom) return core::Error{"more than " + std::to_string(kRoom) + " pictures at once"};
    slots_[slot] = {std::move(image), sampler, {}};
    write(slot, slots_[slot]);
    return slot;
}

void TextureTable::remove_locked(std::uint32_t slot)
{
    if (slot >= slots_.size() || !slots_[slot].image) return;
    slots_[slot] = {};
    free_.push_back(slot);
}

void TextureTable::remove(std::uint32_t slot)
{
    std::lock_guard hold(lock_);
    if (slot >= slots_.size()) return;
    for (const std::uint32_t other : slots_[slot].others) remove_locked(other);
    remove_locked(slot);
}

std::uint32_t TextureTable::read_as(std::uint32_t slot, bool smooth, bool repeats)
{
    std::lock_guard hold(lock_);
    if (slot >= slots_.size() || !slots_[slot].image) return kWhite;
    SamplerKind want = slots_[slot].sampler;
    want.smooth = smooth;
    want.of_world = want.smooth_when_small = false;
    want.repeats_u = want.repeats_v = repeats;
    if (want == slots_[slot].sampler) return slot;
    for (const std::uint32_t other : slots_[slot].others)
        if (slots_[other].sampler == want) return other;
    const std::uint32_t made = free_slot();
    if (made == kRoom) return slot;
    slots_[made] = {slots_[slot].image, want, {}};
    write(made, slots_[made]);
    slots_[slot].others.push_back(made);
    return made;
}

std::shared_ptr<Image> TextureTable::image_of(std::uint32_t slot) const
{
    std::lock_guard hold(lock_);
    return slot < slots_.size() ? slots_[slot].image : nullptr;
}

void TextureTable::set_filter(TextureFilter filter, int anisotropy, float correction, float flat_correction)
{
    std::lock_guard hold(lock_);
    const Smoothing world{filter == TextureFilter::smooth ? static_cast<float>(std::clamp(anisotropy, 1, 16)) : 1.0f, correction}, flat{kFlatAnisotropy, flat_correction};
    if (filter == filter_ && world == world_ && flat == flat_) return;
    filter_ = filter;
    world_ = world;
    flat_ = flat;
    drop_samplers();
    for (std::uint32_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].image) write(i, slots_[i]);
}

bool TextureTable::place(TextureWindow &, std::span<std::uint32_t>) const { return true; }

} // namespace render
