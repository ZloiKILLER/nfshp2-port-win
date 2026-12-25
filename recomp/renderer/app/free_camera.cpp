#include "app/free_camera.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

constexpr float kStickTurnRate = 2.2f;                  // radians a second with a stick held over
constexpr float kSteepest = 1.55f;                      // short of straight up, where a heading means nothing
constexpr float kSettles = 0.07f;                       // seconds in which the flight follows the hand
constexpr float kSlowest = 0.5f, kFastest = 400;

core::Vec3 direction(float heading, float pitch)
{
    return {std::cos(heading) * std::cos(pitch), std::sin(heading) * std::cos(pitch), std::sin(pitch)};
}

} // namespace

world::Camera camera_at(const CameraPlace &place, float far_distance)
{
    world::Camera c;
    c.position = place.position;
    c.forward = direction(place.heading, place.pitch);
    c.up = {0, 0, 1};
    if (place.fov_y > 0) c.fov_y = place.fov_y;
    c.far_distance = far_distance;
    return c;
}

CameraPlace place_of(const world::Camera &c)
{
    const core::Vec3 f = core::normalize(c.forward);
    return {c.position, std::atan2(f.y, f.x), std::asin(std::clamp(f.z, -1.0f, 1.0f)), c.fov_y};
}

void FreeCamera::put(const CameraPlace &place)
{
    previous_ = current_ = place;
    velocity_ = {};
    put_ = true;
}

void FreeCamera::set_speed(float speed) { speed_ = std::clamp(speed, kSlowest, kFastest); }

void FreeCamera::step(const Wishes &w, double seconds)
{
    const float dt = static_cast<float>(seconds);
    jumped_ = put_;
    put_ = false;
    previous_ = current_;
    if (w.speed_notches != 0) set_speed(speed_ * std::pow(1.2f, w.speed_notches));

    current_.heading += w.turn_left + w.turn_rate_left * kStickTurnRate * dt;
    current_.pitch = std::clamp(current_.pitch + w.turn_up + w.turn_rate_up * kStickTurnRate * dt, -kSteepest, kSteepest);

    const core::Vec3 ahead = direction(current_.heading, current_.pitch);
    const core::Vec3 right{std::sin(current_.heading), -std::cos(current_.heading), 0};
    core::Vec3 wanted = ahead * w.ahead + right * w.right + core::Vec3{0, 0, w.up};
    if (const float l = core::length(wanted); l > 1) wanted = wanted * (1 / l);
    wanted = wanted * (speed_ * (w.fast ? 6.0f : 1.0f) * (w.slow ? 0.2f : 1.0f));
    velocity_ += (wanted - velocity_) * (1 - std::exp(-dt / kSettles));
    if (core::length(velocity_) < 0.001f) velocity_ = {};
    current_.position += velocity_ * dt;
}

void FreeCamera::carry(core::Vec3 before, core::Vec3 now, float turned)
{
    const core::Vec3 arm = current_.position - before;
    current_.position = now + core::rotation_z(turned).direction(arm);
    velocity_ = core::rotation_z(turned).direction(velocity_);
    current_.heading += turned;
}

} // namespace app
