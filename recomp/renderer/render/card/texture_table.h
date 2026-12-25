// All pictures that surfaces, particles and quads show: a texture is a number, a slot of this table. Any thread.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "render/card/memory.h"

namespace render {

class Copies;

struct SamplerKind {
    bool repeats_u = true, repeats_v = true;
    bool smooth = true;
    bool blend_levels = true;
    float level_bias = 0;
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
    // The same picture read another way, for quads. Lives as long as `slot`. The slot itself if there is no room.
    std::uint32_t read_as(std::uint32_t slot, bool smooth, bool repeats);
    std::shared_ptr<Image> image_of(std::uint32_t slot) const;

    float anisotropy() const { return anisotropy_; }
    // `correction`: to the level of every picture this filter reads (card/level_check.h). The card must be idle.
    void set_anisotropy(int anisotropy, float correction);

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

    bool is_anisotropic(const SamplerKind &kind) const { return kind.smooth && anisotropy_ > 1; }
    float bias_of(const SamplerKind &kind) const { return kind.level_bias + (is_anisotropic(kind) && kind.blend_levels ? correction_ : 0); }

    float anisotropy_ = 1, correction_ = 0;
    mutable std::mutex lock_;

private:
    std::uint32_t free_slot();
    void remove_locked(std::uint32_t slot);
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
};

} // namespace render
