// Where a car stands and how its moving parts are turned.
#pragma once
#include <array>

#include "app/ground_map.h"
#include "core/geometry.h"
#include "core/math.h"
#include "world/car.h"

namespace app {

struct CarPose {
    core::Affine body;                                  // x forward, y left, z up; the origin a little above the ground (CarShape::sole)
    std::array<float, 4> spin{};                        // radians each wheel has turned, by CarModel::wheels
    float steer = 0;                                    // radians, to the left, of the front wheels
    float speed = 0;                                    // metres a second
    bool braking = false;
};

struct CarShape {                                       // what placing a car needs to know of it
    std::array<core::Vec2, 4> wheels{{{1.3f, 0.8f}, {1.3f, -0.8f}, {-1.3f, -0.8f}, {-1.3f, 0.8f}}};
    std::array<float, 4> radius{0.33f, 0.33f, 0.33f, 0.33f};
    std::array<float, 4> sole{};                        // the height of each wheel's lowest point: the ground lies there, below the origin
    core::Aabb bounds{{-2.2f, -1, 0}, {2.2f, 1, 1.3f}};
    float wheelbase() const { return std::max(0.5f, (wheels[0].x + wheels[1].x - wheels[2].x - wheels[3].x) / 2); }
};
CarShape shape_of(const world::CarModel &car);

// A car at that point, turned that way, its wheels on the ground. Where there is none it stands level at the point's height.
core::Affine stand_on(const GroundMap &ground, const CarShape &shape, core::Vec3 position, float heading);

} // namespace app
