// The game's letters: a texture and where each letter lies in it.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/math.h"
#include "core/name.h"
#include "world/ids.h"

namespace world {

struct Glyph {
    char32_t code = 0;
    core::Vec2 uv_low, uv_high;         // 0..1 in the texture
    core::Vec2 size;                    // in units of the font's height
    core::Vec2 offset;                  // from the pen to its top left corner, y down
    float advance = 0;                  // how far the pen goes
};

struct Font {
    std::string name;
    core::NameHash hash;
    TextureId texture;                  // in the library it was loaded with
    std::vector<Glyph> glyphs;          // by code
    struct Kerning {
        char32_t left = 0, right = 0;
        float advance = 0;
    };
    std::vector<Kerning> kerning;       // by left, then right
};

} // namespace world
