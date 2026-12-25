#include "audio/sides.h"

#include <algorithm>
#include <cmath>

namespace audio {
namespace {

constexpr float kSpeedOfSound = 350;                    // metres a second, the game's
constexpr float kFastest = 80;                          // a listener or a sound that jumps farther is not heard as moving

// How loud one side is while the sound goes over to the other: `gone` 0, all here, to 1, all there. A quarter of a cosine, so that both
// together stay as loud, and near the end it falls away faster. This is the game's curve to 0.016 of full loudness, which had steps.
float loudness(float gone)
{
    constexpr float kFallsFrom = 0.885f;
    return std::cos(gone * core::kPi / 2) * std::min(1.0f, (1 - gone) / (1 - kFallsFrom));
}

} // namespace

Sides sides_for_pan(float pan)
{
    const float to_right = (std::clamp(pan, -1.0f, 1.0f) + 1) / 2;
    return {loudness(to_right), loudness(1 - to_right)};
}

Bearing bearing_for_angle(float angle)
{
    const float turn = std::remainder(angle, 2 * core::kPi);            // -pi .. pi
    const float side = std::abs(turn) / (core::kPi / 2);                // 1: straight to the side, 2: behind
    const float pan = side <= 1 ? side : 2 - side;
    return {turn > 0 ? -pan : pan, side > 1};
}

Placed hear_place(const SoundPlace &place, std::span<const Listener> listeners)
{
    const Listener *nearest = nullptr;
    float distance = 0;
    for (const Listener &l : listeners) {
        const float d = core::length(place.position - l.position);
        if (nearest && d >= distance) continue;
        nearest = &l;
        distance = d;
    }
    if (!nearest) return {};
    Placed heard;
    const float full = std::max(place.full_volume_within, 0.01f), silent = place.silent_beyond;
    if (distance <= full) heard.volume = distance <= silent ? 1.0f : 0.0f;
    else if (distance < silent) heard.volume = (full / distance - full / silent) / (1 - full / silent);     // 1 / distance, moved to reach 0

    const core::Vec3 to = place.position - nearest->position, left = core::cross(nearest->up, nearest->forward);
    const float ahead = core::dot(to, nearest->forward), aside = core::dot(to, left);
    if (ahead != 0 || aside != 0) heard.angle = std::atan2(aside, ahead);
    if (place.doppler != 0 && distance > 0) {
        const float leaving = core::dot(place.velocity - nearest->velocity, to) / distance;
        if (std::abs(leaving) < kFastest) heard.pitch = 1 - place.doppler * leaving / kSpeedOfSound;
    }
    return heard;
}

} // namespace audio
