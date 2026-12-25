// The soft shade under a car, laid on the ground as it slopes there.
#pragma once
#include <optional>
#include <span>

#include "core/geometry.h"
#include "core/math.h"

namespace app {

struct LaidShade {                      // render::GroundShade's
    core::Affine place;                 // z: the ground's normal; x: the car's own along the ground
    core::Aabb box;
};
// corners: where the game laid the picture's, in the world, straight under or over the car's own. Those that lie off the plane of most of them
// (past the edge of a bridge) do not tilt it. Nothing: a car on its nose has none.
std::optional<LaidShade> lay_shade(const core::Affine &car, std::span<const core::Vec3> corners);

} // namespace app
