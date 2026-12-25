// Rain and snow round the camera: drops with a place of their own in a box that goes with it, so none is ever born or kept count of.
#pragma once
#include <vector>

#include "core/math.h"
#include "render/frame.h"

namespace app {

struct FallingLook {
    world::TextureRef drop, flake;
};
// Adds one batch each for rain and snow above 0. `seconds`: the scene's clock now, `step` before that the step before.
void add_falling(std::vector<render::ParticleBatch> &batches, const FallingLook &look, core::Vec3 camera, float rain, float snow, double seconds, double step);

} // namespace app
