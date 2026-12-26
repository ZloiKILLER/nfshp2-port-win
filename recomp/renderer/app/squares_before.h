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
// For each piece of now which one of before it is, -1: it was not there. Pieces go by their numbers. A text that comes in over the screen's
// edge has more of its letters with every step, and those that were there show what they showed; one with other letters, and more or fewer of
// them, is another text. Nothing: none of it goes on from the step before.
std::vector<int> same_pieces(std::span<const unsigned> numbers_before, std::span<const Square> before, std::span<const unsigned> numbers_now, std::span<const Square> now, float unit);

// before, now: the same pieces, one for one, in two steps. unit: one of the screen's 512 across, in the squares' own numbers.
std::vector<SquareBefore> squares_before(std::span<const Square> before, std::span<const Square> now, float unit);

} // namespace app
