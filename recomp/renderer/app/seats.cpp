#include "app/seats.h"

#include <utility>

namespace app {

StagedDrivers seat_drivers(disc::Drivers drivers, world::LibraryId library)
{
    StagedDrivers staged;
    staged.library = library;
    for (disc::Person &p : drivers.people) {
        const disc::Figure &figure = drivers.figures[static_cast<std::size_t>(p.figure)];
        for (world::TextureRef &t : p.look.textures)
            if (t.texture.valid()) t.library = library;
        staged.people.push_back({figure.still, p.look, figure.name.starts_with("Cop")});
    }
    staged.assets = std::move(drivers.assets);
    return staged;
}

void add_driver(render::Frame &frame, const StagedDrivers &drivers, const world::CarModel &car, const CarPlacing &placing, std::uint32_t light)
{
    if (car.facts.use == world::CarUse::traffic) return;
    std::vector<const StagedDrivers::Sitting *> fitting;
    for (const StagedDrivers::Sitting &s : drivers.people)
        if (s.cop == (car.facts.use == world::CarUse::cop)) fitting.push_back(&s);
    if (fitting.empty()) return;
    const StagedDrivers::Sitting &who = *fitting[static_cast<std::size_t>(placing.id / kCarPartIds) % fitting.size()];

    const core::Affine seat = core::translation(car.facts.driver_offset);
    world::Instance instance;
    instance.id = placing.id + kCarPartIds - 1;
    instance.owner = placing.id;
    instance.library = drivers.library;
    instance.model = who.model;
    instance.previous = placing.previous.body * seat;
    instance.current = placing.current.body * seat;
    instance.flags = world::InstanceFlag::car | world::InstanceFlag::no_ao;
    if (placing.jumped) instance.flags.set(world::InstanceFlag::jumped);
    instance.light = light;
    instance.look = static_cast<std::uint32_t>(frame.looks.size());
    frame.looks.push_back(who.look);
    frame.instances.push_back(instance);
}

} // namespace app
