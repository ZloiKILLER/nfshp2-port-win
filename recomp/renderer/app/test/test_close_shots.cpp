// The cameras right by a car: their curves, where cars will be, which shot has room, and how a camera keeps clear of what it comes to.
#include <algorithm>
#include <cmath>
#include <vector>

#include "app/close_shots.h"
#include "app/test/parts.h"
#include "core/testing.h"

using core::Vec3;
using core::testing::near;

namespace {

app::RoadLoop straight()
{
    std::vector<Vec3> points;
    for (int i = 0; i < 200; ++i) points.push_back({static_cast<float>(i) * 4 - 40, 0, 0});
    return {points, false};
}

app::ShotCar car_at(float x, float y, float speed)
{
    app::ShotCar c;
    c.pose.origin = {x, y, 0};
    c.speed = {speed, 0, 0};
    return c;
}

app::CloseShot beside_the_car(float y)                  // 3 m from it and level
{
    app::CloseShot s;
    s.eye = {{0, y, 1}, {1, y, 1}, {2, y, 1}};
    s.look = {{0, 0, 0.5f}, {0, 0, 0.5f}};
    s.eye_pace = s.look_pace = 0.25f;
    return s;
}

struct Ride {
    float closest = 1, highest = 0, fastest = 0;        // of the way, metres, metres a second
    float to_wall = 1e9f;
};

// 6 seconds at 30 m/s with one camera.
Ride ride(const app::CloseShot &shot, const app::ShotSurroundings &around)
{
    const app::RoadLoop way = straight();
    app::CloseCamera camera;
    camera.begin(shot, car_at(0, 0, 30));
    Ride out;
    Vec3 before;
    for (int i = 0; i <= 360; ++i) {
        const app::ShotCar car = car_at(static_cast<float>(i) / 2, 0, 30);
        const Vec3 eye = camera.step(way, car, around, 0, i ? 1 / 60.0f : 0).eye, by = eye - car.pose.origin;
        if (i) out.fastest = std::max(out.fastest, core::length(by - before) * 60);
        before = by;
        out.closest = std::min(out.closest, camera.reach()), out.highest = std::max(out.highest, camera.lift());
        for (const app::ShotWall &w : around.walls) {
            const core::Vec2 side = w.b - w.a, off = core::Vec2{eye.x, eye.y} - w.a;
            const float along = std::clamp(core::dot(off, side) / core::dot(side, side), 0.0f, 1.0f);
            out.to_wall = std::min(out.to_wall, core::length(off - side * along));
        }
    }
    return out;
}

void test_curves()
{
    const app::CloseShot shot = beside_the_car(3);
    CHECK(core::length(shot.eye_at(0) - Vec3{0, 3, 1}) < 1e-4f && core::length(shot.eye_at(4) - Vec3{1, 3, 1}) < 1e-4f);
    CHECK(core::length(shot.eye_at(100) - Vec3{2, 3, 1}) < 1e-4f);                         // it stays where its curve ends
    CHECK(near(app::mirrored(shot).eye_at(4).y, -3, 1e-4) && near(app::mirrored(shot).eye_at(4).x, 1, 1e-4));
}

void test_cars_ahead()
{
    const app::RoadLoop way = straight();
    app::ShotCar car = car_at(0, 2, 30);
    CHECK(core::length(app::CarsAhead(way, car, 0).at(2).origin - Vec3{60, 2, 0}) < 0.1f);
    CHECK(near(app::CarsAhead(way, car, 3).at(2).origin.x, 54, 0.1));
    CHECK(near(app::CarsAhead(way, car, 3).at(100).origin.x, 150, 0.1));                   // it has stopped, not gone back
    car.speed = {-30, 0, 0};
    CHECK(near(app::CarsAhead(way, car, 0).at(1).origin.x, -30, 0.1));
    car.speed = {30, 1, 0};                                                               // to the side a little more, then no more
    const float side = app::CarsAhead(way, car, 0).at(5).origin.y;
    CHECK(side > 2.5f && side < 3);
    CHECK(near(app::CarsAhead(app::RoadLoop{}, car, 0).at(2).origin.y, 4, 1e-3));          // no way known: straight ahead
    // round a bend of 50 m to the left
    std::vector<Vec3> bend;
    for (int i = 0; i < 100; ++i) bend.push_back({50 * std::sin(static_cast<float>(i) * 0.05f), 50 - 50 * std::cos(static_cast<float>(i) * 0.05f), 0});
    const app::RoadLoop turn(bend, false);
    const core::Affine later = app::CarsAhead(turn, car_at(0, 0, 25), 0).at(3.14159f);
    CHECK(core::length(later.origin - Vec3{50, 50, 0}) < 2 && later.x.y > 0.95f);
}

void test_choice()
{
    const app::RoadLoop way = straight();
    const std::vector<app::CloseShot> shots = {beside_the_car(3), beside_the_car(-3)};
    app::ShotSurroundings around;
    CHECK(app::choose_shot(shots, way, car_at(0, 0, 30), around, 0, 6, 0) == 0 && app::choose_shot(shots, way, car_at(0, 0, 30), around, 0, 6, 1) == 1);
    around.walls = {{{100, 2.5f}, {140, 2.5f}, 0, 3}};                                    // comes on the left in three seconds
    CHECK(app::choose_shot(shots, way, car_at(0, 0, 30), around, 0, 6, 0) == 1 && app::choose_shot(shots, way, car_at(0, 0, 30), around, 0, 2, 0) == 0);
    around.walls = {{{100, 2.5f}, {100, 9}, 0, 3}, {{150.4f, -2.5f}, {150.4f, -9}, 0, 3}}; // thin ones across it: neither side
    CHECK(app::choose_shot(shots, way, car_at(0, 0, 30), around, 0, 6, 0) == -1);
    around.walls = {{{100, 2.5f}, {140, 2.5f}, 5, 9}};                                    // overhead
    CHECK(app::choose_shot(shots, way, car_at(0, 0, 30), around, 0, 6, 0) == 0);
    around.walls.clear(), around.cars = {car_at(30, 3, 10)};                              // passed on the left in a second and a half
    CHECK(app::choose_shot(shots, way, car_at(0, 0, 30), around, 0, 6, 0) == 1);
}

void test_clear_of_walls()
{
    app::ShotSurroundings around;
    const Ride open = ride(beside_the_car(3), around);
    CHECK(open.closest == 1 && open.highest == 0 && open.fastest < 0.5f);
    around.walls = {{{80, 2.5f}, {120, 2.5f}, 0, 3}};
    const Ride wall = ride(beside_the_car(3), around);
    CHECK(wall.closest < 0.6f && wall.to_wall > 0.75f && wall.fastest < 6);
    around.walls = {};
    around.add({Vec3{-50, -20, 0.8f}, Vec3{400, -20, 0.8f}, Vec3{0, 400, 0.8f}}, false, false);        // the ground close under it
    const Ride low = ride(beside_the_car(3), around);
    CHECK(near(low.highest, 0.35, 0.02) && low.closest == 1);
}

void test_pieces()
{
    app::ShotSurroundings around;
    around.add({Vec3{0, 0, 1}, Vec3{0, 0, 4}, Vec3{8, 0, 1}}, true, false);
    around.add({Vec3{0, 0, 1}, Vec3{0, 0, 4}, Vec3{8, 0, 1}}, true, true);
    around.add({Vec3{0, 0, 0}, Vec3{4, 0, 0}, Vec3{0, 4, 0}}, false, false);
    CHECK(around.walls.size() == 2 && around.ground.size() == 1);
    CHECK(near(core::length(around.walls[0].b - around.walls[0].a), 8, 1e-4) && around.walls[0].low == 1 && around.walls[0].high == 4 && around.walls[1].high > 1e6f);
}

} // namespace

void test_close_shots()
{
    test_curves();
    test_cars_ahead();
    test_choice();
    test_clear_of_walls();
    test_pieces();
}
