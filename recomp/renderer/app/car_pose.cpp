#include "app/car_pose.h"

#include <algorithm>
#include <cmath>

namespace app {

CarShape shape_of(const world::CarModel &car)
{
    CarShape s;
    for (std::size_t i = 0; i < 4; ++i) {
        const world::Wheel &w = car.wheels[i];
        if (w.radius <= 0) continue;                    // the data has none: a boat of a car keeps the usual ones
        s.wheels[i] = {w.position.x, w.position.y};
        s.radius[i] = w.radius;
        s.sole[i] = w.position.z - w.radius;
    }
    if (!car.bounds.empty()) s.bounds = car.bounds;
    return s;
}

core::Affine stand_on(const GroundMap &ground, const CarShape &shape, core::Vec3 position, float heading)
{
    const core::Affine level = core::translation(position) * core::rotation_z(heading);
    std::array<core::Vec3, 4> at;
    const auto below = ground.under(position, 1.5f, 3);
    const float middle_height = below ? below->point.z : position.z;
    for (std::size_t i = 0; i < 4; ++i) {
        at[i] = level.point({shape.wheels[i].x, shape.wheels[i].y, 0});
        at[i].z = middle_height;
        // A wheel beside the road on a steep bank would tip the car over: no steeper than a steep road.
        const float most = 0.4f * core::length(shape.wheels[i]);
        if (const auto hit = ground.under(at[i], 1.5f, 3)) at[i].z = std::clamp(hit->point.z, middle_height - most, middle_height + most);
    }
    // Four points need not lie in a plane: the car leans as the middles of its sides do.
    const core::Vec3 front = (at[0] + at[1]) * 0.5f, rear = (at[2] + at[3]) * 0.5f, left = (at[0] + at[3]) * 0.5f, right = (at[1] + at[2]) * 0.5f;
    const core::Vec3 x = core::normalize(front - rear), z = core::normalize(core::cross(x, left - right));
    if (core::length(x) == 0 || z.z <= 0) return level;
    core::Affine a{x, core::cross(z, x), z, {}};
    // The ground's height at the car's origin follows from the plane.
    const core::Vec3 middle = (at[0] + at[1] + at[2] + at[3]) * 0.25f;
    const float ground_there = middle.z - ((position.x - middle.x) * z.x + (position.y - middle.y) * z.y) / z.z;
    // The wheels' soles are a line in the car's space, not always level and not through its origin: that line lies on the ground.
    const float sole_front = (shape.sole[0] + shape.sole[1]) / 2, sole_rear = (shape.sole[2] + shape.sole[3]) / 2;
    const float front_x = (shape.wheels[0].x + shape.wheels[1].x) / 2, slope = (sole_front - sole_rear) / shape.wheelbase(), own_pitch = std::atan(slope);
    a = a * core::rotation_y(own_pitch);
    a.origin = core::Vec3{position.x, position.y, ground_there} - z * ((sole_front - slope * front_x) * std::cos(own_pitch));
    return a;
}

} // namespace app
