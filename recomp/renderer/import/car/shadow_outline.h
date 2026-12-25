// The rough shape a car's sharp shadow is cast from.
#pragma once
#include <cstddef>
#include <span>
#include <vector>

#include "import/car/car_list.h"

namespace disc {

// Points in the car's space. Cast along the sun onto the ground, their convex hull is the shadow's outline.
std::vector<core::Vec3> read_shadow_outline(std::span<const std::byte> geometry, const CarRecord &car);

} // namespace disc
