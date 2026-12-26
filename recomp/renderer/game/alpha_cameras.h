// Extras, Alpha Cameras: what its parts share. The cameras of the countdown and of the finish are alpha_cameras.cpp's, the driver after the
// finish is driver_after_finish.cpp's.
#pragma once
#include "game/game.h"

namespace game {

// The driver's gestures came from the build A0.98; the exe carries them (DRIVER_FINISH in speed.rc, tools/recomp/make_early_driver.py).
void driver_after_finish(u32 car);                      // glad or upset, by the place, for about six seconds from now
void driver_clips_ready();                              // gives them to the game, once

// Their place in the port's own memory past the PS2's 32 MB (ps2.h's list), after the tyre marks (marks.cpp).
inline constexpr u32 kDriverClipsOff = 203u << 20, kDriverClipsRoom = 0x80000;
static_assert(kDriverClipsOff + kDriverClipsRoom <= EXT_MAX);

} // namespace game
