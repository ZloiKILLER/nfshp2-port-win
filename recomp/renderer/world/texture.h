// A picture for the renderer: RGBA, a byte each, with its smaller levels.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/name.h"

namespace world {

enum class Wrap : std::uint8_t { repeat, clamp };

// How see-through the picture itself is, found by looking at its pixels.
enum class AlphaKind : std::uint8_t {
    opaque,                             // 255 everywhere
    cut,                                // only 0 and 255
    smooth,                             // values between
};

// What shines by itself in a picture: a screen that shows more than white has it lighter than white (render/shaders/radiance.glsl, which
// counts them as they are here).
enum class LightSource : std::uint8_t {
    none,
    sun,                                // its disc
    glare,                              // round a lamp
    car_lamp,                           // a car's own, switched on
    fire,
    spark,
};

struct Texture {
    std::string name;                   // the data's own, upper case
    core::NameHash hash;

    int width = 0;                      // of the largest level; not always powers of two
    int height = 0;
    int levels = 1;                     // each half the one before, down to 1
    std::vector<std::uint8_t> rgba;     // the levels one after another, rows from the top. Colours as the game shows them (gamma, not
                                        // linear). Alpha 255 is all of it.
    AlphaKind alpha = AlphaKind::opaque;

    Wrap wrap_u = Wrap::repeat;
    Wrap wrap_v = Wrap::repeat;
    bool smooth = true;                 // false: nearest pixel
    bool smooth_when_small = false;     // the same where a pixel takes in more than a texel, for render::TextureFilter::own
    bool blend_levels = true;           // false: one level at a time
    float level_bias = 0;               // added to the level the card works out
    LightSource light_source = LightSource::none;

    std::uint32_t content_id = 0;       // the number data/replace names a picture by; the same for the same picture on the disc
    bool replaced = false;              // the pixels came from data/replace

    std::size_t level_offset(int level) const           // of a level's first byte in rgba
    {
        std::size_t at = 0;
        for (int i = 0; i < level; ++i) at += level_bytes(i);
        return at;
    }
    std::size_t level_bytes(int level) const
    {
        return static_cast<std::size_t>(level_width(level)) * static_cast<std::size_t>(level_height(level)) * 4;
    }
    int level_width(int level) const { return width >> level > 0 ? width >> level : 1; }
    int level_height(int level) const { return height >> level > 0 ? height >> level : 1; }
};

} // namespace world
