// Plants that give way under a car: how high they are when, whose car is on them, and a replay in between.
#include <cmath>

#include "app/pressed_plants.h"
#include "app/test/parts.h"
#include "core/testing.h"

using core::Vec3;
using core::testing::near;

namespace {

void test_heights()
{
    app::PressedPlants p;
    p.stand_all(2);
    p.go_to(10);
    CHECK(p.height(0) == 1);
    CHECK(p.touch(0) && p.height(0) == 1);              // it goes down from there, it does not leap
    float before = 1, lowest = 1, largest = 0;
    for (int i = 1; i <= 60; ++i) {                     // the car is on it for 0.1 s
        p.go_to(10 + static_cast<float>(i) / 60);
        if (i <= 6) CHECK(!p.touch(0));
        const float h = p.height(0);
        lowest = std::min(lowest, h), largest = std::max(largest, std::abs(h - before)), before = h;
    }
    CHECK(near(before, 0.25, 1e-4) && lowest > 0.05f && lowest < 0.15f && largest < 0.2f);
    CHECK(p.height(1) == 1);
    p.go_to(30.05f);                                    // 20 s after the car has left it
    CHECK(near(p.height(0), 0.25, 1e-4));
    before = p.height(0), largest = 0;
    float highest = 0;
    for (int i = 0; i <= 620; ++i) {
        p.go_to(30.05f + static_cast<float>(i) / 60);
        const float h = p.height(0);
        highest = std::max(highest, h), largest = std::max(largest, std::abs(h - before)), before = h;
    }
    CHECK(before == 1 && highest > 1.1f && highest < 1.25f && largest < 0.01f);
}

void test_again()
{
    app::PressedPlants p;
    p.stand_all(1);
    p.go_to(1);
    CHECK(p.touch(0));
    p.go_to(15);
    CHECK(p.touch(0) && near(p.height(0), 0.25, 1e-4)); // one that lies stays down, and for 20 s from now
    p.go_to(15.2f);
    CHECK(near(p.height(0), 0.25, 1e-4));
    p.go_to(34);
    CHECK(near(p.height(0), 0.25, 1e-4));
    p.go_to(38.5f);                                     // half way up
    const float half = p.height(0);
    CHECK(half > 0.5f && half < 0.95f);
    CHECK(p.touch(0) && p.height(0) == half);
    p.go_to(39);
    CHECK(near(p.height(0), 0.25, 1e-4));
    p.go_to(100);
    CHECK(p.height(0) == 1);
    CHECK(p.touch(0));
    p.go_to(101);
    CHECK(near(p.height(0), 0.25, 1e-4));
}

void test_replay()
{
    app::PressedPlants p;
    p.stand_all(2);
    for (const float at : {5.0f, 50.0f}) p.go_to(at), p.touch(0);
    p.go_to(55), p.touch(1);
    p.go_to(60);
    p.go_to(40);                                        // a replay from there
    CHECK(p.height(0) == 1 && p.height(1) == 1);
    p.go_to(50);
    CHECK(p.touch(0));
    p.go_to(51);
    CHECK(near(p.height(0), 0.25, 1e-4) && p.height(1) == 1);
    p.go_to(40);                                        // once more, and left before the end
    p.go_to(41);
    p.go_to(60.02f);
    CHECK(near(p.height(0), 0.25, 1e-4) && near(p.height(1), 0.25, 1e-4));
    p.go_to(5.1f);                                      // from the start, with a car on it
    CHECK(p.height(0) < 1 && p.height(1) == 1);
    p.stand_all(2);                                     // another race: it comes by the same moment of its own clock
    p.go_to(1);
    p.go_to(60);
    CHECK(p.height(0) == 1 && p.height(1) == 1);
}

void test_cars_on_plants()
{
    core::Affine car = core::rotation_z(core::kPi / 2);                 // it looks along y
    car.origin = {100, 200, 30};
    const auto on = [&](Vec3 foot) { return app::car_on_plant(car, 2.3f, 0.95f, foot, 1.2f); };
    CHECK(on({100, 200, 30}) && on({100, 203.4f, 30}) && !on({100, 203.6f, 30}));
    CHECK(on({102.1f, 200, 30}) && !on({102.2f, 200, 30}) && on({97.9f, 200, 30}));
    CHECK(!on({101.9f, 203.3f, 30}));                   // off its corner
    CHECK(!on({100, 200, 28.5f}) && on({100, 200, 29.5f}));             // it flies over; it bounces
}

} // namespace

void test_plants()
{
    test_heights();
    test_again();
    test_replay();
    test_cars_on_plants();
}
