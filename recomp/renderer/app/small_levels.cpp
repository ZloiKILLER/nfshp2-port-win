#include "app/small_levels.h"

#include <algorithm>
#include <cstddef>

namespace app {

void add_small_levels(world::Texture &t)
{
    t.levels = 1;
    while (t.level_width(t.levels - 1) > 1 || t.level_height(t.levels - 1) > 1) {
        const int from = t.levels - 1, w = t.level_width(from), h = t.level_height(from), to_w = t.level_width(from + 1), to_h = t.level_height(from + 1);
        const std::size_t source = t.level_offset(from), target = t.rgba.size();
        t.rgba.resize(target + static_cast<std::size_t>(to_w) * static_cast<std::size_t>(to_h) * 4);
        for (int y = 0; y < to_h; ++y)
            for (int x = 0; x < to_w; ++x) {
                int alpha = 0, colour[3] = {}, plain[3] = {};
                for (int k = 0; k < 4; ++k) {
                    const int sx = std::min(x * 2 + (k & 1), w - 1), sy = std::min(y * 2 + (k >> 1), h - 1);
                    const std::uint8_t *p = &t.rgba[source + (static_cast<std::size_t>(sy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(sx)) * 4];
                    alpha += p[3];
                    for (int c = 0; c < 3; ++c) colour[c] += p[c] * p[3], plain[c] += p[c];
                }
                std::uint8_t *p = &t.rgba[target + (static_cast<std::size_t>(y) * static_cast<std::size_t>(to_w) + static_cast<std::size_t>(x)) * 4];
                for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(alpha ? (colour[c] + alpha / 2) / alpha : (plain[c] + 2) / 4);
                p[3] = static_cast<std::uint8_t>((alpha + 2) / 4);
            }
        ++t.levels;
    }
}

} // namespace app
