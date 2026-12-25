// What a car has that world::CarModel has no place for yet. load_car (import/cars.h) gives the car alone.
#pragma once
#include <array>
#include <string_view>
#include <vector>

#include "core/result.h"
#include "import/car/same_place.h"
#include "import/car/slots.h"
#include "import/loading.h"
#include "world/car.h"

namespace disc {

struct CarExtras {
    // Each window is a slot of its own, window_slot(0..5), and shows one of these: whole, cracked, broken, shattered. From cracked on
    // it has no reflection. breakables() (car_tables.h) says how much damage each step takes.
    std::array<world::TextureId, 4> window_pictures;
    std::array<bool, kWindows> has_window{};            // the first body has it
    bool windows_break = true;

    // The marks of a dented car as a second picture of the first body's own triangles, for the cars whose marks are exactly those. Each
    // three are a triangle; how strong the marks are at a corner is the damage of mark_vertex. The part `scuffs` has them too, as a
    // layer of its own that is nowhere closer to the body than kCoat.
    std::vector<MarkCorner> marks_on_body;
    world::TextureId marks_picture;

    std::vector<core::Vec3> shadow_outline;             // see shadow_outline.h
    world::TextureId shadow_edge_picture;               // of the sharp shadow: how it fades out at its edge
    world::TextureId showroom_shadow_picture;           // instead of CarModel::shadow_texture in the menus; none for traffic

    std::vector<core::NameHash> replaced_pictures, replaced_lights;     // named on the disc, not there: shown as the game's default ones
    int unknown_markers = 0;
    SamePlace same_places;                              // of all its models together
    int raised_marks = 0;                               // vertices
};

struct ImportedCar {
    world::CarModel car;
    CarExtras extras;
};

enum class CarLightKit { race, showroom };              // the light materials have two sets of numbers

// `name`: a folder's (F50), or a car's of the game's list that has no folder of its own (F50HP).
core::Result<ImportedCar> import_car(Loading &loading, std::string_view name, CarLightKit kit = CarLightKit::race);

} // namespace disc
