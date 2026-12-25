// The people who sit in the cars. One set for all of them: who sits where is chosen by the car's number.
#pragma once
#include <vector>

#include "app/car_parts.h"
#include "import/drivers.h"
#include "render/frame.h"

namespace app {

struct StagedDrivers {
    world::LibraryId library;
    world::AssetLibrary assets;                         // pixels and vertices are gone: they are on the card
    struct Sitting {
        world::ModelId model;                           // sits still and holds the wheel
        world::InstanceLook look;
        bool cop = false;
    };
    std::vector<Sitting> people;
};
StagedDrivers seat_drivers(disc::Drivers drivers, world::LibraryId library);

// Nobody in a car of the traffic.
void add_driver(render::Frame &frame, const StagedDrivers &drivers, const world::CarModel &car, const CarPlacing &placing, std::uint32_t light);

} // namespace app
