// A car of the data made ready to stand in the world: its parts as instances, its skin and lamps as a look.
#pragma once
#include <cstdint>

#include "app/car_pose.h"
#include "render/frame.h"
#include "world/car.h"

namespace app {

struct CarLamps {
    bool headlights = false, brakelights = false;
};

struct CarPlacing {
    std::uint64_t id = 0;                               // the car's; its parts take the next kCarPartIds
    CarPose previous, current;
    bool jumped = false;
    int skin = 0;                                       // a place in CarModel::skins
    CarLamps lamps;
};
inline constexpr std::uint64_t kCarPartIds = 64;             // the last one is the driver's

world::InstanceLook car_look(const world::CarModel &car, world::LibraryId library, int skin, CarLamps lamps);

// Adds the car's instances, look and shadow to the frame. `light`: its rig in Frame::light_rigs; `shadow_from`: see light_rules.h.
void add_car(render::Frame &frame, const world::CarModel &car, world::LibraryId library, const CarShape &shape, const CarPlacing &placing, std::uint32_t light,
             core::Vec3 shadow_from);

} // namespace app
