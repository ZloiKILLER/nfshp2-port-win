#include "app/try_ride.h"

#include <algorithm>
#include <cmath>

#include "app/step_clock.h"
#include "app/viewer_world.h"

namespace app {
namespace {

// Seen from above, as two boxes; the second one's corners and middle line in the first one's box, and the other way round.
bool is_inside(const CarShape &a, const core::Affine &at_a, const CarShape &b, const core::Affine &at_b)
{
    constexpr float kMirror = 0.1f;                     // they may brush
    const core::Affine back = core::inverse(at_a);
    for (int i = 0; i <= 8; ++i)
        for (const float side : {b.bounds.low.y, 0.0f, b.bounds.high.y}) {
            const float along = b.bounds.low.x + (b.bounds.high.x - b.bounds.low.x) * static_cast<float>(i) / 8;
            const core::Vec3 p = back.point(at_b.point({along, side, 0}));
            if (p.x > a.bounds.low.x + kMirror && p.x < a.bounds.high.x - kMirror && p.y > a.bounds.low.y + kMirror && p.y < a.bounds.high.y - kMirror) return true;
        }
    return false;
}

} // namespace

RideFound try_ride(std::unique_ptr<StagedTrack> track, const std::vector<std::string> &cars, const std::vector<CarShape> &shapes, double seconds)
{
    RideFound found;
    if (track->road.empty()) return found;
    const GroundMap &ground = track->ground;
    ViewerWorld world(cars, cars);
    world.take_track(std::move(track));
    for (std::size_t i = 0; i < cars.size(); ++i) {
        auto car = std::make_unique<StagedCar>();
        car->model.name = cars[i];
        car->shape = shapes[i % shapes.size()];
        world.take_car(std::move(car));
    }
    if (const RoadLoop &road = world.track()->road; road.closed()) {                       // from behind the grid, to pass those who stand there
        const RoadLoop::Place p = road.at(road.nearest(world.track()->scene.start_grid.front().pose.origin).at - 250);
        world.put_camera({p.position + core::Vec3{0, 0, 2}, p.heading, 0, 0});
    }
    world.step({}, kStepSeconds);
    Wishes drive, ride;
    drive.drive_first = drive.drive_second = true;
    ride.ride_along = true;
    world.step(drive, kStepSeconds);
    found.lowest = 1e9f;
    const int steps = static_cast<int>(std::lround(seconds / kStepSeconds));
    for (int i = 0; i < steps; ++i) {
        world.step(i == 0 ? ride : Wishes(), kStepSeconds);
        const core::Vec3 eye = world.camera().current().position;
        found.farthest = std::max(found.farthest, core::length(eye - world.cars()[0].placing.current.body.origin));
        if (const auto hit = ground.under(eye, 0, 50)) found.lowest = std::min(found.lowest, eye.z - hit->point.z);
        else if (const auto above = ground.under(eye + core::Vec3{0, 0, 5}, 0, 5)) found.lowest = std::min(found.lowest, eye.z - above->point.z);
        const std::vector<PlacedCar> &all = world.cars();
        for (std::size_t a = 0; a < std::min<std::size_t>(2, all.size()); ++a)
            for (std::size_t b = a + 1; b < all.size(); ++b)
                if (core::length(all[a].placing.current.body.origin - all[b].placing.current.body.origin) < 6 &&
                    (is_inside(all[a].car->shape, all[a].placing.current.body, all[b].car->shape, all[b].placing.current.body) ||
                     is_inside(all[b].car->shape, all[b].placing.current.body, all[a].car->shape, all[a].placing.current.body)))
                    ++found.through;
    }
    found.seconds = seconds;
    return found;
}

} // namespace app
