// The named points of a car: its lamps' glows and the places the game's effects come from.
#pragma once
#include <cstddef>
#include <span>
#include <vector>

#include "core/result.h"
#include "import/car/car_list.h"
#include "world/car.h"

namespace disc {

struct CarMarkers {
    std::vector<world::CarLight> lights;
    std::vector<world::CarEmitterPlace> emitters;
    int unknown = 0;                    // names the game has no use for either
};
// `body_origin`: of the first body's pivot; the points are counted from it.
CarMarkers read_markers(std::span<const std::byte> geometry, const CarRecord &car, core::Vec3 body_origin);

} // namespace disc
