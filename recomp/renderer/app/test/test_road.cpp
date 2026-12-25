#include <algorithm>
#include <cmath>

#include "app/ride_along.h"
#include "app/step_clock.h"
#include "app/test/made_up.h"
#include "app/test/parts.h"
#include "core/testing.h"

using core::testing::near;

namespace {

void test_ground()
{
    // A bridge over a road: two grounds at one place.
    auto square = [](float z, std::uint8_t kind) {
        const core::Vec3 a{-10, -10, z}, b{10, -10, z}, c{10, 10, z}, d{-10, 10, z};
        return std::vector<world::GroundTriangle>{{{a, b, c}, kind}, {{a, c, d}, kind}};
    };
    std::vector<world::GroundTriangle> all = square(0, 1);
    for (const auto &t : square(6, 21)) all.push_back(t);
    world::GroundTriangle wall{{core::Vec3{0, 0, 0}, core::Vec3{0, 5, 0}, core::Vec3{0, 5, 9}}, 17, true};
    all.push_back(wall);
    const app::GroundMap ground(all);
    const auto below = ground.under({1, 1, 0.5f}), on = ground.under({1, 1, 6.5f});
    CHECK(below && near(below->point.z, 0) && below->terrain == 1);
    CHECK(on && near(on->point.z, 6) && on->terrain == 21 && near(on->normal.z, 1));
    CHECK(!ground.under({11, 0, 0}));
    CHECK(!ground.under({1, 1, 100}, 2, 50));
    CHECK(app::GroundMap().empty() && !app::GroundMap().under({0, 0, 0}));
}

void test_finding()
{
    const app::GroundMap ground(made_up::oval());
    const app::RoadLoop road = app::find_road(ground, made_up::start());
    CHECK(road.closed());
    const float round = 2 * made_up::kStraight + 2 * core::kPi * made_up::kRadius;
    CHECK(near(road.length(), round, 25));
    float sharpest = 0, farthest = 0, widest_step = 0;
    core::Vec3 before = road.at(0).position;
    for (float d = 0; d < road.length(); d += 1) {
        const app::RoadLoop::Place p = road.at(d);
        const auto hit = ground.under(p.position, 1, 2);
        CHECK(hit && hit->terrain == 1);                // never off the asphalt
        if (hit) farthest = std::max(farthest, std::abs(hit->point.z - p.position.z));
        sharpest = std::max(sharpest, std::abs(p.curvature));
        widest_step = std::max(widest_step, core::length(p.position - before));
        before = p.position;
    }
    CHECK(sharpest < 1.6f / made_up::kRadius && sharpest > 0.6f / made_up::kRadius);
    CHECK(farthest < 0.3f && widest_step < 1.2f);
    CHECK(core::length(road.at(road.length()).position - road.at(0).position) < 0.01f);
    const app::RoadLoop::Spot far_side = road.nearest({150, 157, 6});
    CHECK(near(road.at(far_side.at).position.x, 150, 0.1) && near(far_side.beside, 3, 0.3));               // it goes back there: +y is its right
    CHECK(near(road.between(road.length() - 5, 10), 15) && near(road.between(10, road.length() - 5), -15));
    const app::RoadLoop open({{0, 0, 0}, {100, 0, 0}, {200, 0, 0}}, false);
    CHECK(near(open.nearest({-7, 2, 0}).at, -7) && near(open.nearest({-7, 2, 0}).beside, 2) && near(open.at(-7).position.x, -7) && near(open.at(203).position.x, 203, 1e-3));

    core::Affine nowhere;
    nowhere.origin = {5000, 0, 0};
    CHECK(app::find_road(ground, nowhere).empty());
}

void test_driving()
{
    const auto track = made_up::track();
    const app::CarShape shape = made_up::car("A")->shape;
    app::RoadDriver driver({10, 1.8f});
    CHECK(driver.jumped());
    float top = 0, slowest_later = 1000;
    core::Affine before;
    bool braked = false;
    int rounds = 0;
    float last = driver.spot().at;
    for (int i = 0; i < 60 * 90; ++i) {
        driver.step(track->road, track->plan, track->ground, shape, app::kStepSeconds);
        const app::CarPose &pose = driver.pose();
        CHECK(driver.jumped() == (i == 0));
        if (i > 0) {
            CHECK(core::length(pose.body.origin - before.origin) < 0.9f);               // nothing it does is a jump
            CHECK(core::dot(pose.body.x, before.x) > 0.999f && core::dot(pose.body.z, before.z) > 0.999f);
        }
        before = pose.body;
        const auto hit = track->ground.under(pose.body.origin, 1, 2);
        CHECK(hit && std::abs(hit->point.z - pose.body.origin.z) < 0.1f);
        top = std::max(top, driver.speed());
        if (i > 60 * 20) slowest_later = std::min(slowest_later, driver.speed());
        braked = braked || pose.braking;
        if (driver.spot().at < last - 100) ++rounds;
        last = driver.spot().at;
    }
    CHECK(top > 30 && top <= 46.1f && slowest_later > 20 && slowest_later < 32 && braked);
    CHECK(rounds >= 1);
    CHECK(driver.pose().spin[0] > 1000);                // 90 seconds of rolling
    CHECK(near(driver.pose().spin[0] * shape.radius[0], static_cast<float>(rounds) * track->road.length() + driver.spot().at - 10, 5));

    // It goes over to another lane without a jump, its nose a little that way.
    driver.keep_to(-2);
    float most = 0;
    for (int i = 0; i < 60 * 5; ++i) {
        const app::RoadLoop::Spot was = driver.spot();
        driver.step(track->road, track->plan, track->ground, shape, app::kStepSeconds);
        const float turned = std::abs(std::remainder(std::atan2(driver.pose().body.x.y, driver.pose().body.x.x) - track->road.at(driver.spot().at).heading, 2 * core::kPi));
        most = std::max(most, turned);
        CHECK(std::abs(driver.spot().beside - was.beside) < 0.12f);
    }
    CHECK(near(driver.spot().beside, -2, 0.05) && most > 0.08f && most < 0.13f);

    // Standing on a slope the car leans with it.
    const core::Affine up_hill = app::stand_on(track->ground, shape, {240, 160, 1.5f}, core::kPi);
    CHECK(up_hill.x.z > 0.03f && near(core::dot(up_hill.x, up_hill.z), 0) && near(core::determinant(up_hill), 1, 1e-4));
    CHECK(app::stand_on(app::GroundMap(), shape, {1, 2, 3}, 0).origin == (core::Vec3{1, 2, 3}));
}

// Flies along with something that goes 40 m/s round `road`, from `car_at`, for as far as told. The camera must not come nearer than half a
// metre to the ground, nor leave the asphalt, nor lose its car.
void test_ride(const app::RoadLoop &road, const app::GroundMap &ground, float car_at, core::Vec3 camera_at, float metres, float arm)
{
    app::FreeCamera camera;
    camera.put({camera_at, road.at(car_at).heading, 0, 0});
    app::RideAlong ride;
    ride.begin(road, ground, {car_at, 0}, camera);
    const float stride = 40 * static_cast<float>(app::kStepSeconds);
    for (float gone = 0; gone < metres; gone += stride) {
        camera.step({}, app::kStepSeconds);
        const float before = car_at + gone, now = before + stride;
        ride.step(road, ground, {before, 0}, {now, 0}, camera);
        const core::Vec3 at = camera.current().position;
        CHECK(near(core::length(at - road.at(now).position), arm, 0.8));
        const auto under = ground.under(at, 3, 10);
        CHECK(!under || (under->terrain == 1 && at.z - under->point.z > 0.49f));
    }
}

void test_riding()
{
    const app::GroundMap ground(made_up::oval());
    const app::RoadLoop road = app::find_road(ground, made_up::start());
    // 14 m behind, all the way round, over the hill; and before the car, as low as it may.
    const app::RoadLoop::Place car = road.at(30);
    test_ride(road, ground, 30, car.position - core::Vec3{14, 0, -1}, road.length(), 14);
    test_ride(road, ground, 30, car.position + core::Vec3{10, 2, 0.6f}, road.length(), 10.2f);
    // From too far off it jumps to behind the car, also where an open way begins and there is no way behind it.
    const app::RoadLoop open({{0, 0, 0}, {100, 0, 0}, {200, 0, 0}}, false);
    test_ride(open, app::GroundMap(), 2, {-60, 0, 5}, 190, 8.4f);

    // It is flown about meanwhile: it stays where it was flown to.
    app::FreeCamera camera;
    camera.put({car.position + core::Vec3{-8, 0, 3}, 0, 0, 0});
    app::RideAlong ride;
    ride.begin(road, ground, {30, 0}, camera);
    app::Wishes back;
    back.ahead = -1;
    float at = 30;
    for (int i = 0; i < 120; ++i, at += 0.5f) {
        camera.step(i < 60 ? back : app::Wishes(), app::kStepSeconds);
        ride.step(road, ground, {at, 0}, {at + 0.5f, 0}, camera);
    }
    CHECK(near(core::length(camera.current().position - road.at(at).position), 8.5 + 15, 1.5));
}

} // namespace

void test_road()
{
    test_ground();
    test_finding();
    test_driving();
    test_riding();
}
