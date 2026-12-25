// One 8x8 block of a movie's picture: from frequencies to brightness.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace disc {

enum class PlaneKind { brightness, colour };

using BlockScale = std::array<std::int16_t, 64>;        // what each frequency is multiplied by, row by row

BlockScale make_scale(PlaneKind kind, int quality);     // quality 1..100
std::size_t place_in_picture_order(std::size_t coded);  // the row-by-row place of the n-th coded frequency

// `frequencies` row by row; `add`: on top of what is there, else round the middle grey.
void draw_block(const std::array<std::int16_t, 64> &frequencies, const BlockScale &scale, std::uint8_t *to, std::size_t stride, bool add);

} // namespace disc
