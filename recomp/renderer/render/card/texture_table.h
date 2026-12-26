// All pictures that surfaces, particles and quads show: a texture is a number, a slot of this table. Any thread.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "render/card/memory.h"
#include "render/settings.h"

namespace render {

class Copies;

struct SamplerKind {
    bool repeats_u = true, repeats_v = true;
    bool smooth = true;
    bool blend_levels = true;
    float level_bias = 0;
    bool of_world = false;              // of what stands in space: read by the player's TextureFilter; else always the same way
    bool smooth_when_small = false;     // with TextureFilter::own
    auto operator<=>(const SamplerKind &) const = default;
};

// The pictures a row of draws shows, for a card whose shaders see only so many at once. A card that sees the whole table needs none of
// this: its windows stay empty, and one goes with every draw.
struct TextureWindow {
    static constexpr std::uint32_t kPlaces = 12;        // shaders/textures.glsl
    std::array<std::uint32_t, kPlaces> what{};          // the table's own numbers
    std::uint32_t count = 0;
    friend bool operator==(const TextureWindow &, const TextureWindow &) = default;
};

class TextureTable {
public:
    static constexpr std::uint32_t kRoom = 16384;
    static constexpr std::uint32_t kWhite = 0;          // a white pixel: what has no picture of its own shows this
    static constexpr std::uint32_t kBlack = 1;

    virtual ~TextureTable() = default;
    TextureTable(const TextureTable &) = delete;
    TextureTable &operator=(const TextureTable &) = delete;

    core::Result<std::uint32_t> add(std::shared_ptr<Image> image, const SamplerKind &sampler);
    void remove(std::uint32_t slot);                    // no picture being drawn may use it any more
    // The same picture read another way, for quads: SamplerKind::of_world is off. Lives as long as `slot`. The slot itself if there is no room.
    std::uint32_t read_as(std::uint32_t slot, bool smooth, bool repeats);
    std::shared_ptr<Image> image_of(std::uint32_t slot) const;

    static constexpr int kFlatAnisotropy = 16;          // of all that is not of_world: a menu's map lies at a slant
    float anisotropy_of(const SamplerKind &kind) const { return !kind.smooth ? 1.0f : kind.of_world ? world_.anisotropy : flat_.anisotropy; }
    // anisotropy: for TextureFilter::smooth. The corrections: to the level of every picture read that way (card/level_check.h), of_world and
    // not. The card must be idle.
    void set_filter(TextureFilter filter, int anisotropy, float correction, float flat_correction);

    // Turns slots into the numbers shaders know their pictures by while `window` is in use, the window having taken them in. False: there
    // is no room for all of them, and nothing has changed. Any thread, for slots that live.
    virtual bool place(TextureWindow &window, std::span<std::uint32_t> slots) const;

protected:
    explicit TextureTable(int anisotropy);
    core::Result<bool> add_stand_ins(Memory &memory, Copies &copies);       // the white pixel and the black one: before anything else
    struct Slot {
        std::shared_ptr<Image> image;
        SamplerKind sampler;
        std::vector<std::uint32_t> others;              // slots of read_as
    };
    // Under the lock:
    virtual void write(std::uint32_t slot, const Slot &what) = 0;           // it has this picture now
    virtual void drop_samplers() = 0;                   // they are made again for the next write

    struct Reading {                                    // what a sampler does
        bool smooth_large = true, smooth_small = true, blend_levels = true, largest_alone = false;
    };
    Reading reading_of(const SamplerKind &kind) const
    {
        if (kind.of_world && filter_ == TextureFilter::nearest) return {false, false, false, true};
        if (kind.of_world && filter_ == TextureFilter::own) return {kind.smooth, kind.smooth_when_small, kind.blend_levels, false};
        return {kind.smooth, kind.smooth, kind.blend_levels, false};
    }
    float bias_of(const SamplerKind &kind) const
    {
        return kind.level_bias + (anisotropy_of(kind) > 1 && kind.blend_levels ? (kind.of_world ? world_ : flat_).correction : 0);
    }

    TextureFilter filter_ = TextureFilter::smooth;
    struct Smoothing {
        float anisotropy = 1, correction = 0;
        friend bool operator==(const Smoothing &, const Smoothing &) = default;
    };
    Smoothing world_, flat_{kFlatAnisotropy, 0};
    mutable std::mutex lock_;

private:
    std::uint32_t free_slot();
    void remove_locked(std::uint32_t slot);
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
};

} // namespace render
