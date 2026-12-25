#include "app/road_driver.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace app {
namespace {

constexpr float kFastest = 46;                          // metres a second, 165 km/h
constexpr float kGrip = 8.5f;                           // metres a second squared, sideways in a bend
constexpr float kBrakes = 7, kEngine = 5;               // the same, along
constexpr float kPiece = 4;                             // metres of the way with one speed

} // namespace

SpeedPlan::SpeedPlan(const RoadLoop &road) : length_(road.length()), closed_(road.closed())
{
    if (road.empty()) return;
    speeds_.resize(static_cast<std::size_t>(length_ / kPiece) + 1);
    const std::size_t n = speeds_.size();
    for (std::size_t i = 0; i < n; ++i) {
        const float bend = std::abs(road.at(static_cast<float>(i) * kPiece).curvature);
        speeds_[i] = std::min(kFastest, std::sqrt(kGrip / std::max(bend, 1e-4f)));
    }
    if (!closed_) speeds_.back() = std::min(speeds_.back(), 12.0f);
    // Each piece no faster than lets the car brake for the next one, twice round so that the beginning knows of the end.
    for (std::size_t k = 2 * n; k-- > 0;) {
        const std::size_t i = k % n;
        if (!closed_ && i + 1 == n) continue;
        const float next = speeds_[(i + 1) % n];
        speeds_[i] = std::min(speeds_[i], std::sqrt(next * next + 2 * kBrakes * kPiece));
    }
}

float SpeedPlan::at(float distance) const
{
    if (speeds_.empty()) return 0;
    if (closed_) distance -= std::floor(distance / length_) * length_;
    const float in_pieces = std::clamp(distance, 0.0f, length_) / kPiece;
    const std::size_t i = std::min(static_cast<std::size_t>(in_pieces), speeds_.size() - 1), next = closed_ ? (i + 1) % speeds_.size() : std::min(i + 1, speeds_.size() - 1);
    return core::lerp(speeds_[i], speeds_[next], std::min(in_pieces - static_cast<float>(i), 1.0f));
}

void RoadDriver::step(const RoadLoop &road, const SpeedPlan &plan, const GroundMap &ground, const CarShape &shape, double seconds)
{
    const float dt = static_cast<float>(seconds);
    jumped_ = !begun_;
    begun_ = true;
    const float wanted = plan.at(distance_), before = speed_;
    speed_ = std::max(0.5f, wanted > speed_ ? std::min(wanted, speed_ + kEngine * dt) : std::max(wanted, speed_ - 1.5f * kBrakes * dt));
    braking_ = speed_ < before - 1.5f * dt || (braking_ && speed_ < before);            // lamps do not flicker with every small bend
    distance_ += speed_ * dt;
    if (distance_ >= road.length()) {
        distance_ = road.closed() ? distance_ - road.length() : 0;
        jumped_ = jumped_ || !road.closed();
    }

    const float stride = speed_ * dt;
    crossing_ += (std::clamp((lane_ - beside_) / 12, -0.12f, 0.12f) - crossing_) * (1 - std::exp(-stride / 4));
    beside_ += crossing_ * stride;
    RoadLoop::Place place = road.at(distance_);
    const float turn = std::atan(place.curvature * shape.wheelbase());
    steer_ += (turn - steer_) * std::min(1.0f, dt / 0.1f);
    const core::Vec3 left{-std::sin(place.heading), std::cos(place.heading), 0};
    place.heading += std::atan(crossing_);
    const core::Affine stands = stand_on(ground, shape, place.position + left * beside_, place.heading);
    if (jumped_) {
        pose_.body = stands;
    } else {
        // The ground's triangles have corners; springs round them off. The wheels go with the body: they are too fast to be seen leaving it.
        const float follow = 1 - std::exp(-dt / 0.06f);
        const float before_z = pose_.body.origin.z, height = before_z + stands.x.z * speed_ * dt;           // where the slope alone would take it
        pose_.body = core::between(core::Affine{pose_.body.x, pose_.body.y, pose_.body.z, stands.origin}, stands, follow);
        pose_.body.x = core::normalize(core::Vec3{std::cos(place.heading), std::sin(place.heading), pose_.body.x.z});
        pose_.body.y = core::normalize(core::cross(pose_.body.z, pose_.body.x));
        pose_.body.z = core::cross(pose_.body.x, pose_.body.y);
        pose_.body.origin.z = std::clamp(core::lerp(height, stands.origin.z, follow), stands.origin.z - 0.08f, stands.origin.z + 0.08f);
        // Off a ledge it falls, it does not vanish and stand below.
        pose_.body.origin.z = std::max(pose_.body.origin.z, before_z - (std::abs(stands.x.z) * speed_ + 7) * dt);
    }
    for (std::size_t i = 0; i < 4; ++i) pose_.spin[i] += speed_ * dt / shape.radius[i];
    pose_.steer = steer_;
    pose_.speed = speed_;
    pose_.braking = braking_;
}

} // namespace app
