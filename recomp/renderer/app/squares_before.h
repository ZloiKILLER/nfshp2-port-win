// Where the pieces of one thing on the screen, a text's letters or a mark on the map, come from in the pictures between two steps.
#pragma once
#include <array>
#include <span>
#include <vector>

#include "render/frame.h"

namespace app {

using Square = std::array<render::QuadCorner, 4>;       // top left, top right, bottom left, bottom right
struct SquareBefore {
    Square corners;
    bool cut = false;                                   // more or less of its picture is there than now: both edge and picture go on
};
// before, now: the same pieces, one for one, in two steps. unit: one of the screen's 512 across, in the squares' own numbers.
std::vector<SquareBefore> squares_before(std::span<const Square> before, std::span<const Square> now, float unit);

} // namespace app
