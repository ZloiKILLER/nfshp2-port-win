#include <algorithm>
#include <cmath>
#include <set>

#include "app/frame_maker.h"
#include "app/seats.h"
#include "app/step_clock.h"
#include "app/test/made_up.h"
#include "app/test/parts.h"
#include "app/try_ride.h"
#include "core/testing.h"

using core::testing::near;

namespace {

app::Wishes wish(bool app::Wishes::*what)
{
    app::Wishes w;
    w.*what = true;
    return w;
}

void test_parts_of_a_car()
{
    const auto car = made_up::car("CAR");
    CHECK(near(car->shape.wheelbase(), 2.5) && near(car->shape.radius[2], 0.3));
    render::Frame frame;
    frame.light_rigs.emplace_back();
    app::CarPlacing placing;
    placing.id = 640;
    placing.current.steer = 0.2f;
    placing.current.spin = {1, 1, 1, 1};
    placing.lamps.brakelights = true;
    placing.skin = 1;
    app::add_car(frame, car->model, car->library, car->shape, placing, 0, {-9000, 0, 9000});
    CHECK(frame.instances.size() == 5);                 // body and four wheels; no dashboard, no blur of a wheel at rest
    CHECK(frame.shadows.size() == 1 && frame.shadows[0].owner == 640 && near(frame.shadows[0].bounds.low.z, 0) && near(frame.shadows[0].bounds.high.z, 1.2));
    std::set<std::uint64_t> ids;
    for (const world::Instance &i : frame.instances) {
        ids.insert(i.id);
        CHECK(i.owner == 640 && i.library == car->library && i.look == 0 && i.light == 0);
        CHECK(i.flags.has(world::InstanceFlag::no_ao) && i.flags.has(world::InstanceFlag::casts_shadow) && i.flags.has(world::InstanceFlag::car));
    }
    CHECK(ids.size() == 5);
    const world::Instance &front_left = frame.instances[1], &front_right = frame.instances[2], &rear_right = frame.instances[3];
    CHECK(near(front_left.current.origin.x, 1.25) && near(front_left.current.origin.y, 0.8));                          // steered about its own middle
    CHECK(near(front_right.current.x.y, std::sin(0.2)) && near(rear_right.current.x.y, 0));
    // Wheels roll forward on both sides, whichever way round they are laid in: their top goes ahead.
    for (const world::Instance *w : {&front_left, &front_right, &rear_right}) CHECK((w->current * core::rotation_y(w->current_spin * 0.1f)).direction({0, 0, 1}).x > 0.05f);
    const world::InstanceLook &look = frame.looks[0];
    CHECK((look.textures[static_cast<std::size_t>(world::TextureSlot::skin)] == world::TextureRef{car->library, world::TextureId{11}}));
    CHECK((look.textures[static_cast<std::size_t>(world::TextureSlot::brakelight_left)] == world::TextureRef{car->library, world::TextureId{21}}));

    placing.current.speed = 30;
    render::Frame fast;
    fast.light_rigs.emplace_back();
    app::add_car(fast, car->model, car->library, car->shape, placing, 0, {});
    CHECK(fast.instances.size() == 9);                  // a disc over each wheel
    CHECK(near(fast.instances[2].tint.w, 0.703) && !fast.instances[2].flags.has(world::InstanceFlag::casts_shadow));
}

void test_who_sits_in_a_car()
{
    disc::Drivers people;
    world::Model sitting;
    sitting.name = "SITTING";
    people.assets.models = {sitting, sitting};
    people.figures = {{.name = "Male", .still = world::ModelId{0}}, {.name = "Cop", .still = world::ModelId{1}}};
    for (int i = 0; i < 3; ++i) {
        disc::Person p;
        p.number = i;
        p.figure = i == 2 ? 1 : 0;
        p.look.textures[static_cast<std::size_t>(world::TextureSlot::skin)].texture = world::TextureId{static_cast<std::uint32_t>(i)};
        people.people.push_back(p);
    }
    const app::StagedDrivers drivers = app::seat_drivers(std::move(people), world::LibraryId{9});

    auto car = made_up::car("CAR");
    car->model.facts.driver_offset = {0.2f, 0.4f, 0.1f};
    app::CarPlacing placing;
    placing.id = 640;
    placing.current.body = core::translation({10, 0, 0});
    render::Frame frame;
    app::add_driver(frame, drivers, car->model, placing, 0);
    CHECK(frame.instances.size() == 1 && frame.looks.size() == 1);
    const world::Instance &driver = frame.instances[0];
    CHECK(driver.owner == 640 && driver.id > 640 && driver.id < 640 + app::kCarPartIds && driver.library == world::LibraryId{9} && driver.model == world::ModelId{0});
    CHECK(near(driver.current.origin.x, 10.2) && near(driver.current.origin.y, 0.4) && near(driver.previous.origin.x, 0.2));
    CHECK(frame.looks[0].textures[static_cast<std::size_t>(world::TextureSlot::skin)].library == world::LibraryId{9});

    car->model.facts.use = world::CarUse::cop;          // an officer, and the only one there is
    app::add_driver(frame, drivers, car->model, placing, 0);
    CHECK(frame.instances.size() == 2 && frame.instances[1].model == world::ModelId{1});
    car->model.facts.use = world::CarUse::traffic;
    app::add_driver(frame, drivers, car->model, placing, 0);
    CHECK(frame.instances.size() == 2);
}

// Round and round, past the cars that stand at the start.
void test_ride_past_the_grid()
{
    const std::vector<app::CarShape> shapes(1);
    const app::RideFound rode = app::try_ride(made_up::track(), {"A", "B", "C"}, shapes, 60);
    CHECK(rode.good());
    auto blocked = made_up::track();
    for (world::StartPlace &p : blocked->scene.start_grid) p.pose.origin.y = 0;
    for (int i = -4; i <= 4; ++i) {                     // from one side of the road to the other
        blocked->scene.start_grid.push_back(blocked->scene.start_grid.front());
        blocked->scene.start_grid.back().pose.origin = {80, 2.0f * static_cast<float>(i), 0.2f};
    }
    const app::RideFound through = app::try_ride(std::move(blocked), {"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L"}, shapes, 60);
    CHECK(through.through > 0 && !through.good());      // the check itself
}

void test_viewing()
{
    app::ViewerWorld world({"A", "B", "C"}, {"A", "B", "C", "D"});
    CHECK(world.wanted_cars() == (std::vector<std::string>{"A", "B", "C"}) && world.wanted_cars().empty());
    world.step({}, app::kStepSeconds);                  // nothing there yet
    render::Frame frame;
    app::make_frame(world, {}, {}, frame);
    CHECK(frame.views.empty() && !frame.scenery.valid());

    CHECK(!world.take_track(made_up::track()));
    for (const char *name : {"A", "B", "C"}) world.take_car(made_up::car(name));
    world.step({}, app::kStepSeconds);
    CHECK(world.cars().size() == 3 && world.cars()[0].placing.jumped && world.camera().jumped());
    CHECK(near(world.cars()[1].placing.current.body.origin.x, 32) && near(world.cars()[1].placing.current.body.origin.z, 0, 0.05));
    world.step({}, app::kStepSeconds);
    CHECK(!world.cars()[0].placing.jumped);

    app::make_frame(world, {}, {}, frame);
    CHECK(frame.views.size() == 7 && frame.views.back().kind == render::ViewKind::main && frame.views.front().kind == render::ViewKind::reflection_face);
    // The faces are a cube round the car: each edge of a picture meets the neighbour's.
    core::Vec3 sum;
    for (int i = 0; i < 6; ++i) {
        const world::Camera &c = frame.views[static_cast<std::size_t>(i)].current;
        CHECK(static_cast<int>(frame.views[static_cast<std::size_t>(i)].face) == i && near(c.fov_y, core::kPi / 2) && near(core::dot(c.forward, c.up), 0));
        sum += c.forward;
    }
    CHECK(near(core::length(sum), 0));
    CHECK(near(core::length(frame.views[0].current.forward - core::Vec3{1, 0, 0}), 0) && near(core::length(frame.views[1].current.forward - core::Vec3{0, -1, 0}), 0));
    const render::View &main = frame.views.back();
    CHECK(main.light < frame.light_rigs.size() && !main.instances.empty() && frame.shadows.size() == 3);
    for (const render::View &v : frame.views)
        for (const render::VisibleInstance &i : v.instances) CHECK(i.index < frame.instances.size());
    CHECK(main.instances.size() == 1 + 3 * 5);          // the sky and three whole cars in front of the first camera

    // One drives off, the camera goes along.
    world.step(wish(&app::Wishes::drive_first), app::kStepSeconds);
    CHECK(world.cars()[0].placing.jumped && !world.cars()[1].placing.jumped);
    world.step(wish(&app::Wishes::ride_along), app::kStepSeconds);
    const float begins = core::length(world.camera().current().position - world.cars()[0].placing.current.body.origin);
    CHECK(world.camera().jumped() && near(begins, 8.4, 0.2));           // it stood 30 m ahead: too far to be flown along with
    for (int i = 0; i < 2400; ++i) {
        world.step({}, app::kStepSeconds);
        const app::CarPlacing &p = world.cars()[0].placing;
        const app::CameraPlace &before = world.camera().previous(), &now = world.camera().current();
        CHECK(!p.jumped && !world.camera().jumped() && core::length(p.current.body.origin - p.previous.body.origin) < 0.9f);
        // A picture between two steps shows both on the way: the car does not tremble before the camera.
        const float arm = core::length(now.position - p.current.body.origin), arm_before = core::length(before.position - p.previous.body.origin);
        CHECK(near(arm, begins, 0.5) && near(arm, arm_before, 0.03));
    }
    world.step(wish(&app::Wishes::drive_first), app::kStepSeconds);
    CHECK(near(world.cars()[0].placing.current.body.origin.x, 40));     // back on the grid

    // One far away is caught up with.
    world.put_camera({{5000, 5000, 100}, 0, 0, 0});
    world.step(wish(&app::Wishes::drive_first), app::kStepSeconds);
    for (int i = 0; i < 200; ++i) world.step({}, app::kStepSeconds);
    world.step(wish(&app::Wishes::ride_along), app::kStepSeconds);
    CHECK(world.camera().jumped() && core::length(world.camera().current().position - world.cars()[0].placing.current.body.origin) < 12);

    // Two drive: it goes on with its own, and with the other one when that is put away.
    world.step(wish(&app::Wishes::drive_second), app::kStepSeconds);
    world.step({}, app::kStepSeconds);
    CHECK(!world.camera().jumped() && core::length(world.camera().current().position - world.cars()[0].placing.current.body.origin) < 12);
    for (int i = 0; i < 100; ++i) world.step({}, app::kStepSeconds);
    world.step(wish(&app::Wishes::drive_first), app::kStepSeconds);
    CHECK(core::length(world.camera().current().position - world.cars()[1].placing.current.body.origin) < 15);
    world.step(wish(&app::Wishes::drive_second), app::kStepSeconds);
    const core::Vec3 left_at = world.camera().current().position;
    world.step({}, app::kStepSeconds);
    CHECK(world.camera().current().position == left_at);                // nobody to fly along with

    // C: a car that is not there yet is asked for, comes, and goes when the next one is wanted.
    app::Wishes before, next;
    before.car = -1;
    next.car = 1;
    world.step(before, app::kStepSeconds);
    CHECK(world.car_looked_at() == "D" && world.cars().size() == 3 && world.wanted_cars() == std::vector<std::string>{"D"});
    world.take_car(made_up::car("D"));
    CHECK(world.take_unused_cars().empty());
    world.step({}, app::kStepSeconds);
    CHECK(world.cars().size() == 4);
    const int skin = world.cars()[3].placing.skin;
    world.step(wish(&app::Wishes::next_paint), app::kStepSeconds);
    CHECK(world.cars()[3].placing.skin == (skin + 1) % 3);
    world.step(next, app::kStepSeconds);
    CHECK(world.car_looked_at() == "A" && world.cars().size() == 4 && world.take_unused_cars().size() == 1);            // A stands there and on the grid
    world.step({}, app::kStepSeconds);
    app::make_frame(world, {}, {}, frame);
    std::set<std::uint64_t> ids;
    for (const world::Instance &i : frame.instances) ids.insert(i.id);
    CHECK(ids.size() == frame.instances.size());

    CHECK(world.take_track(made_up::track()) != nullptr);
    CHECK(world.weather_choice() == 0);
    world.step(wish(&app::Wishes::next_weather), app::kStepSeconds);
    CHECK(world.weather_choice() == 1 && world.weather().fog.amount == 0);
}

} // namespace

void test_world()
{
    test_parts_of_a_car();
    test_who_sits_in_a_car();
    test_ride_past_the_grid();
    test_viewing();
}
