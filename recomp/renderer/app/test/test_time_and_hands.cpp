#include <cmath>

#include "app/controls.h"
#include "app/free_camera.h"
#include "app/picture_meter.h"
#include "app/step_clock.h"
#include "app/test/parts.h"
#include "core/testing.h"

using core::testing::near;
using platform::Key;

namespace {

void test_clock()
{
    // Whatever the rate of the pictures, the world makes 60 steps a second.
    for (const double rate : {24.0, 60.0, 143.85, 500.0}) {
        app::StepClock clock;
        int steps = 0;
        bool within = true;
        for (int i = 0; i < static_cast<int>(rate * 10); ++i) {
            steps += clock.advance(1 / rate);
            within = within && clock.fraction() >= 0 && clock.fraction() <= 1;
        }
        CHECK(within);
        CHECK(std::abs(steps - 600) <= 1);
    }
    app::StepClock clock;
    CHECK(clock.advance(5) <= 6);                       // a long stop is not made up for
    CHECK(clock.advance(1 / 60.0) <= 2);
}

void test_meter()
{
    app::PictureMeter meter;
    bool fresh = false;
    for (int i = 0; i <= 200; ++i) fresh = meter.add(i / 200.0, 2, 1) || fresh;
    CHECK(fresh);
    CHECK(near(meter.pictures_a_second(), 200, 1));
    CHECK(near(meter.gpu_ms(), 2) && near(meter.cpu_ms(), 1));
}

platform::InputState with_keys(std::initializer_list<Key> down, std::initializer_list<Key> pressed = {})
{
    platform::InputState s;
    for (const Key k : down) s.keyboard.down.set(static_cast<std::size_t>(k));
    for (const Key k : pressed) s.keyboard.pressed.set(static_cast<std::size_t>(k));
    return s;
}

void test_wishes()
{
    const app::Wishes w = app::read_wishes(with_keys({Key::w, Key::a, Key::left_shift}, {Key::page_down, Key::c}), true, 1);
    CHECK(w.ahead == 1 && w.right == -1 && w.fast && w.track == 1);
    CHECK(w.car == -1);                                 // Shift: the one before
    CHECK(app::read_wishes(with_keys({Key::w, Key::s}), true, 1).ahead == 0);
    CHECK(app::read_wishes(with_keys({Key::left_alt}, {Key::enter}), false, 1).window_mode);
    CHECK(!app::read_wishes(with_keys({}, {Key::enter}), false, 1).window_mode);

    platform::InputState mouse;
    mouse.mouse.moved_x = 100;
    CHECK(app::read_wishes(mouse, true, 1).turn_left < 0);
    CHECK(app::read_wishes(mouse, false, 1).turn_left == 0);

    platform::InputState pad;
    pad.pads.resize(1);
    pad.pads[0].left_y = 0.1f;
    CHECK(app::read_wishes(pad, false, 1).ahead == 0);  // a stick that hangs a little
    pad.pads[0].left_y = 1;
    CHECK(near(app::read_wishes(pad, false, 1).ahead, 1, 1e-3));

    // Several pictures between two steps, then several steps between two pictures: nothing pressed or turned is lost or counted twice.
    app::Wishes first, second;
    first.turn_left = 0.1f, first.track = 1, first.help = true, first.ahead = 1;
    second.turn_left = 0.2f, second.car = 1;
    first.add(second);
    CHECK(near(first.turn_left, 0.3) && first.track == 1 && first.car == 1 && first.help && first.ahead == 0);
    first.ahead = 1;
    float turned = 0;
    int tracks = 0, held = 0;
    for (int i = 0; i < 3; ++i) {
        const app::Wishes part = first.part(i, 3);
        turned += part.turn_left;
        tracks += part.track;
        held += part.ahead == 1 ? 1 : 0;
    }
    CHECK(near(turned, 0.3) && tracks == 1 && held == 3);
}

void test_camera()
{
    app::FreeCamera camera;
    camera.put({{10, 20, 5}, core::kPi / 2, 0, 0});
    camera.step({}, app::kStepSeconds);
    CHECK(camera.jumped() && camera.current().position == (core::Vec3{10, 20, 5}));
    camera.set_speed(10);
    app::Wishes ahead;
    ahead.ahead = 1;
    for (int i = 0; i < 120; ++i) camera.step(ahead, app::kStepSeconds);
    CHECK(!camera.jumped());
    CHECK(camera.current().position.y > 38 && camera.current().position.y < 40.5f && near(camera.current().position.x, 10, 1e-3));
    app::Wishes right;
    right.right = 1;
    for (int i = 0; i < 60; ++i) camera.step(right, app::kStepSeconds);
    CHECK(camera.current().position.x > 15);            // looking along y, the right is along x
    app::Wishes up;
    up.turn_up = 9;
    camera.step(up, app::kStepSeconds);
    const world::Camera c = app::camera_at(camera.current(), 1000);
    CHECK(c.forward.z > 0.99f && c.forward.z < 1);

    const app::CameraPlace place{{1, 2, 3}, 2.5f, -0.4f, 0.8f}, back = app::place_of(app::camera_at(place, 1000));
    CHECK(near(back.heading, 2.5) && near(back.pitch, -0.4) && near(back.fov_y, 0.8));

    camera.put({{5, 0, 1}, 0, 0, 0});
    camera.carry({0, 0, 0}, {100, 0, 0}, core::kPi / 2);
    CHECK(near(camera.current().position.x, 100, 1e-4) && near(camera.current().position.y, 5, 1e-4) && near(camera.current().heading, core::kPi / 2));
}

} // namespace

void test_time_and_hands()
{
    test_clock();
    test_meter();
    test_wishes();
    test_camera();
}
