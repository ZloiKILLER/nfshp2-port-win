// The numbers about cars that the game kept in its program and not in its data. They are source here like any other.
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/math.h"
#include "world/model.h"

namespace disc {

struct CarTexts {                       // of the car-select screen: numbers of texts in the language files
    std::int16_t car;                   // CarRecord::number
    std::uint16_t figures;              // which of the lists of figures below, one text a car
    std::uint16_t full_name, short_name;

    int zero_to_sixty() const { return 42000 + figures; }
    int miles_an_hour() const { return 43000 + figures; }
    int km_an_hour() const { return 43100 + figures; }
    int power() const { return 44000 + figures; }
};
std::span<const CarTexts> car_texts();

// Where a car's lights face; a light's marker has the number of one.
std::span<const core::Vec3> light_directions();

struct Breakable {                      // a thing that breaks off or cracks as the body round it is dented
    std::string_view name;              // of its marker in the car's file
    std::array<float, 3> from_damage;   // of its sector, 0..1: cracked, broken, shattered
    bool is_window;                     // loses its reflection as well
};
std::span<const Breakable> breakables();                // in the order the damage code numbers them
std::span<const int> cars_with_unbreakable_windows();   // CarRecord::number

struct DriverMove {                     // a stretch of a motion (drivers.h)
    std::string_view name, motion;
    int first_frame, frames;
    int stop_frame;                     // it waits there until it is let go; 0: it does not
    int hit_may_cut_in;                 // 0: no hit breaks it off; else only one of a higher rank than this
    bool blends_with_steering;          // over its first and last five frames
    bool adds_to_steering;              // each bone's turn away from frame kStraightAhead is put on top of the steering's
};
std::span<const DriverMove> driver_moves();
inline constexpr int kStraightAhead = 30;               // the frame of DRIVER_ANIM01 with the steering wheel in the middle; 15 and 45 its ends

// The seen size (world::seen_size, of a ball of kCarBall metres) down to which the first, second and third body are drawn.
std::span<const float> body_sizes();
inline constexpr float kCarBall = 3.0f;

} // namespace disc
