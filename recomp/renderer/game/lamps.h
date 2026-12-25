// The lamps of a track's tunnels, which of them cast a car's shadow, and the roof that keeps the sun's off (Shadows: Very High).
#pragma once
#include "game/track.h"
#include "render/frame.h"

namespace game {

// `shadow` has its place, bounds and the sun's strength where it is: it gets its lamps, and in a tunnel loses the sun's shadow. info, slot:
// which car, at which of its places (DrawnCar).
void tunnel_over_car(const Track &track, u32 info, int slot, float sunlight, render::Shadow &shadow);

} // namespace game
