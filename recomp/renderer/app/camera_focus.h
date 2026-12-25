// The game's depth of field as world::Camera has it.
#pragma once
#include "world/camera.h"

namespace app {

// distance: metres to what is sharp; depth: how far the sharp part reaches, half of it before that and half behind. The game goes from sharp
// to soft in `steps` steps of its depth's, which are even in 1 / distance, 2048 of them from the near plane on. What is so near that its depth
// has too few steps for it stays sharp. Neither a distance nor a depth: everything is sharp.
void set_focus(world::Camera &camera, float distance, float depth, int steps);

} // namespace app
