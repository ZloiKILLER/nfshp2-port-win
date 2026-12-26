// Extras, Extra Cars & Liveries: the paints of the build A0.98 the released game has not, for the player to choose in the car selection,
// and the two cars of it (alpha_editions.h).
#pragma once
#include "game/game.h"

namespace game {

// Where they lie in the port's own memory past the PS2's 32 MB (ps2.h's list), after the driver's gestures (alpha_cameras.h): the paints and
// their pictures, then the table of cars.
inline constexpr u32 kAlphaCarsOff = 204u << 20, kAlphaPaintsRoom = 0x180000, kAlphaCarsRoom = 0x1a0000;
static_assert(kAlphaCarsOff + kAlphaCarsRoom <= EXT_MAX);

} // namespace game
