// A track and a car made up for the tests: an oval of asphalt with a hill, and a box on four wheels.
#pragma once
#include <memory>
#include <vector>

#include "app/staged.h"

namespace made_up {

inline constexpr float kStraight = 300, kRadius = 80;                   // metres
std::vector<world::GroundTriangle> oval();
core::Affine start();                                                   // on the first straight, along x
std::unique_ptr<app::StagedTrack> track();
std::unique_ptr<app::StagedCar> car(const char *name);

} // namespace made_up
