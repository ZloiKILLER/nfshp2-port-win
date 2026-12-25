#include "app/ride_along.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

constexpr float kBehind = 8, kAbove = 2.6f;             // where it stands behind a car it had to jump to
constexpr float kLooksDown = -10 * core::kDegree;

core::Vec3 along(float heading) { return {std::cos(heading), std::sin(heading), 0}; }
core::Vec3 leftwards(float heading) { return {-std::sin(heading), std::cos(heading), 0}; }

float ahead_of(const RoadLoop::Place &place, core::Vec3 position) { return core::dot(position - place.position, along(place.heading)); }

} // namespace

void RideAlong::begin(const RoadLoop &road, const GroundMap &ground, RoadLoop::Spot car, FreeCamera &camera)
{
    const RoadLoop::Place there = road.at(car.at);
    if (core::length(there.position + leftwards(there.heading) * car.beside - camera.current().position) > kInSight) {
        ahead_ = -kBehind;
        const RoadLoop::Place p = road.at(car.at + ahead_);
        core::Vec3 at = p.position + leftwards(p.heading) * car.beside + core::Vec3{0, 0, kAbove};
        if (const auto hit = ground.under(at, 1, kAbove)) at.z = std::max(at.z, hit->point.z + kAboveGround);
        camera.put({at, p.heading, kLooksDown, 0});
        return;
    }
    ahead_ = 0;                                         // from the car to the place of the way beside the camera, by ever smaller strides
    for (int i = 0; i < 8; ++i) ahead_ += ahead_of(road.at(car.at + ahead_), camera.current().position);
}

void RideAlong::step(const RoadLoop &road, const GroundMap &ground, RoadLoop::Spot before, RoadLoop::Spot now, FreeCamera &camera)
{
    const RoadLoop::Place was = road.at(before.at + ahead_);
    // The player flew on: another place of the way is beside the camera now. Far off on the inner side of a bend there is no such place.
    const float flew = ahead_of(was, camera.current().position);
    const bool inside = was.curvature * core::dot(camera.current().position - was.position, leftwards(was.heading)) > 0.5f;
    const float moves = std::abs(flew) > 0.5f && !inside ? std::clamp(flew, -5.0f, 5.0f) : 0.0f;
    ahead_ += moves;
    const RoadLoop::Place from = moves == 0 ? was : road.at(before.at + ahead_), to = road.at(now.at + ahead_);
    camera.carry(from.position, to.position + leftwards(to.heading) * (now.beside - before.beside), std::remainder(to.heading - from.heading, 2 * core::kPi));
    const core::Vec3 at = camera.current().position;
    if (const auto hit = ground.under(at, 1, kAboveGround)) camera.lift_to(hit->point.z + kAboveGround);
}

} // namespace app
