// The cameras right by a car: where each is by the second, which of them has room where the car is going, and how one keeps clear of walls,
// of the ground and of other cars without a jerk.
#pragma once
#include <array>
#include <span>
#include <vector>

#include "app/road_loop.h"
#include "core/math.h"

namespace app {

// One shot, in the car's own space.
struct CloseShot {
    std::vector<core::Vec3> eye, look;                  // corners of smooth curves
    float eye_pace = 0, look_pace = 0;                  // corners a second

    core::Vec3 eye_at(float seconds) const;
    core::Vec3 look_at(float seconds) const;
};
CloseShot mirrored(const CloseShot &shot);              // from the car's other side

struct ShotCar {
    core::Affine pose;                                  // the origin on the ground below its middle
    core::Vec3 speed;                                   // metres a second
    float half_length = 2.2f, half_width = 0.95f, height = 1.25f;
};

struct ShotWall {                                       // seen from above
    core::Vec2 a, b;
    float low = 0, high = 0;
};

// What a camera by the car can run into.
struct ShotSurroundings {
    std::vector<ShotWall> walls;
    std::vector<std::array<core::Vec3, 3>> ground;
    std::vector<ShotCar> cars;                          // the others

    void add(const std::array<core::Vec3, 3> &piece, bool wall, bool endless_up);
};

// Where cars will be: each goes on along the way, about as far from its middle as it is now. A way that is empty is straight ahead.
class CarsAhead {
public:
    // slowing: metres a second a second
    CarsAhead(const RoadLoop &way, const ShotCar &car, float slowing);
    core::Affine at(float seconds) const;

private:
    const RoadLoop &way_;
    core::Affine now_;
    core::Vec3 straight_;
    RoadLoop::Spot spot_;
    float pace_ = 0, drift_ = 0, slowing_ = 0, turned_ = 0, above_ = 0;
    bool along_ = false;
};

// Which of the shots has room for all of the next `seconds`: one of those, by `dice` from 0 to 1. -1: none has.
int choose_shot(std::span<const CloseShot> shots, const RoadLoop &way, const ShotCar &car, const ShotSurroundings &around, float slowing, float seconds,
                float dice);

class CloseCamera {
public:
    struct View {
        core::Vec3 eye, look;
    };
    void begin(const CloseShot &shot, const ShotCar &car);
    // The next step of the world, `seconds` long.
    View step(const RoadLoop &way, const ShotCar &car, const ShotSurroundings &around, float slowing, float seconds);

    float reach() const { return reach_; }              // of the way from the car to its place in the shot: 1 is all of it
    float lift() const { return lift_; }                // metres over its place

private:
    CloseShot shot_;
    core::Affine turn_;                                 // the car's, without its shaking
    float time_ = 0;
    float reach_ = 1, reach_speed_ = 0, lift_ = 0, lift_speed_ = 0;
    bool first_ = true;
};

} // namespace app
