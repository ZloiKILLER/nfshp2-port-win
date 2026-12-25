#include "app/light_rules.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace app {
namespace {

constexpr core::Vec3 kDaylight{-7400, 0, 5500};         // metres: every track's main light shines from there
constexpr float kDaylightColour = 0.625f;
constexpr core::Vec3 kSunIfNone{-16384, 0, 7000};
constexpr int kMostLamps = 2;                           // on one thing
constexpr int kMostAmbients = 10;

// 1 up to fade_start, 0 at the reach, by the square of the distance.
float influence(const world::TrackLight &light, float distance)
{
    const float d2 = distance * distance, near2 = light.fade_start * light.fade_start, far2 = light.reach * light.reach;
    return d2 <= near2 ? 1.0f : 1.0f - (d2 - near2) / (far2 - near2);
}

} // namespace

world::LightRig light_at(const world::TrackScene &track, core::Vec3 position)
{
    world::LightRig rig;
    core::Vec3 ground_tone, added;
    float ground_strength = 1, added_strength = 0, added_influence = 0;                 // of the daylight: less in a tunnel
    float nearest = std::numeric_limits<float>::max();
    int lamps = 0, ambients = 0;
    for (const world::TrackLight &light : track.lights) {
        const float distance = core::length(position - light.position);
        if (distance >= light.reach) continue;
        const float by = influence(light, distance);
        if (light.kind == world::TrackLightKind::lamp) {
            if (lamps == kMostLamps) continue;
            // Lamps give no blue: their light is always warm.
            rig.lights[static_cast<std::size_t>(++lamps)] = {core::normalize(light.position - position), {light.colour.x * by, light.colour.y * by, 0}};
        } else if (light.ambient_adds) {
            if (ambients++ >= kMostAmbients || by <= 0) continue;
            added += light.colour * by;
            added_strength += light.intensity * by;
            added_influence += by;
        } else if (distance < nearest) {
            nearest = distance;
            ground_tone = light.colour;
            ground_strength = light.intensity;
        }
    }
    const float of_added = added_influence > 1 ? 1 / added_influence : added_influence, of_ground = std::max(0.0f, 1 - added_influence);
    rig.ambient = ground_tone * of_ground + added * of_added;
    if (rig.ambient == core::Vec3{}) rig.ambient = core::Vec3{1, 1, 1} * 0.664f;
    const float daylight = ground_strength * of_ground + added_strength * of_added;
    rig.sunlight = std::clamp(daylight, 0.0f, 1.0f);
    rig.lights[0] = {core::normalize(kDaylight - position), core::Vec3{1, 1, 1} * (kDaylightColour * std::max(rig.sunlight, 0.7f))};
    return rig;
}

ShadowStrength shadow_strength(const world::LightRig &light)
{
    constexpr float kNone = 0.4f, kCast = 0.703f, kUnderLeast = 0.547f, kUnderMost = 1.094f;           // of LightRig::sunlight
    const float open = std::clamp((light.sunlight - kNone) / (1 - kNone), 0.0f, 1.0f);
    return {kCast * open, std::lerp(kUnderLeast, kUnderMost, open)};
}

float sun_in_tunnel(float strength, float roofed, float lamp)
{
    // On the game's tracks every place of a tunnel's road is within 69 metres of one of its lamps, and no bridge over a road is within 180.
    constexpr float kTunnel = 80, kNone = 120, kLeast = 0.01f;
    const float t = std::clamp((lamp - kTunnel) / (kNone - kTunnel), 0.0f, 1.0f), near = 1 - t * t * (3 - 2 * t);
    const float left = strength * (1 - near * std::clamp(roofed, 0.0f, 1.0f));
    return left < kLeast ? 0.0f : left;
}

float roofed_by_light(float sunlight)
{
    constexpr float kInTunnel = 0.75f, kOpen = 0.95f;
    return std::clamp((kOpen - sunlight) / (kOpen - kInTunnel), 0.0f, 1.0f);
}

float shadow_reach(const core::Aabb &bounds)
{
    constexpr float kWhole = 4, kPast = 1.2f, kGone = 2.5f;                             // all of it to there, or as far as the car itself goes and a little more
    return kGone * std::max(kWhole, core::length(bounds.half_size()) + kPast);
}

core::Vec3 shadow_light(const world::TrackScene &track, core::Vec3 position)
{
    constexpr float kLowest = 25.27f * core::kDegree;
    const core::Vec3 light = track.sun.present ? track.sun.shadow_position : kSunIfNone;
    const core::Vec3 to = light - position;
    const float away = core::length(to), across = std::hypot(to.x, to.y);
    if (away == 0 || std::atan2(to.z, across) >= kLowest) return light;
    const core::Vec3 side = across > 0 ? core::Vec3{to.x / across, to.y / across, 0} : core::Vec3{1, 0, 0};
    return position + side * (away * std::cos(kLowest)) + core::Vec3{0, 0, away * std::sin(kLowest)};
}

} // namespace app
