// The game's own list of its cars and of their paints, as the global file has it.
#pragma once
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/math.h"
#include "core/name.h"
#include "core/result.h"
#include "world/car.h"

namespace disc {

struct CarWheelRecord {
    core::Vec3 position;
    float radius = 0, width = 0;
    float side_shift = 0;               // added to y where it is drawn
};

struct CarRecord {
    int number = 0;                     // its place in the list
    std::string name;                   // F50HP: a faster F50 is a car of its own with the models of the F50
    std::string models;                 // the folder's, and what the names of its models and pictures begin with
    std::string maker;
    world::CarUse use = world::CarUse::racing;
    bool open_top = false;
    bool has_dashboard = false;
    core::Vec3 headlight_position;
    float headlight_fov = 0;
    core::Vec3 driver_offset;
    core::Vec3 steering_wheel_offset;
    core::Vec3 center_of_gravity;
    std::array<CarWheelRecord, 4> wheels;               // as world::CarModel's
    core::Vec3 size;                    // the body's length, width, height as the driving has them, not as it is drawn
    int default_skin = 0;               // the first the menu shows
};

struct SkinRecord {
    int car = 0;                        // CarRecord::number
    int number = 0;                     // of the picture: F50_SKIN2
    std::string name;
    core::NameHash paint;               // a light material
};

struct CarList {
    std::vector<CarRecord> cars;
    std::vector<SkinRecord> skins;
};
core::Result<CarList> read_car_list(std::span<const std::byte> file);

// By its own name, or by its folder's: then the first car that uses it. Null: there is none.
const CarRecord *find_car(const CarList &list, std::string_view name);

} // namespace disc
