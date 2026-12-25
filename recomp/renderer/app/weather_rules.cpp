#include "app/weather_rules.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace app {
namespace {

struct Mixed {
    float strength = 0;
    world::Fog fog;                                     // its colour and distances; amount unused
    bool any = false;
};

Mixed mix(const world::TrackScene &track, world::WeatherKind kind, core::Vec3 position)
{
    constexpr int kMostFading = 3;                      // that count at one place
    struct Part {
        const world::WeatherRegion *region;
        float weight;
    };
    std::array<Part, kMostFading + 1> parts{};
    int fading = 0;
    const world::WeatherRegion *root = nullptr;         // one without a soft edge lies under the others
    float nearest = std::numeric_limits<float>::max(), sum = 0;
    for (const world::WeatherRegion &region : track.weather) {
        if (region.kind != kind) continue;
        const float away = core::length(position - region.position);
        if (away >= region.radius) continue;
        if (region.falloff_start >= region.radius) {
            if (away < nearest) root = &region, nearest = away;
        } else if (fading < kMostFading) {
            const float start2 = region.falloff_start * region.falloff_start;
            const float weight = std::min(1.0f, 1 - (away * away - start2) / (region.radius * region.radius - start2));
            parts[static_cast<std::size_t>(fading++)] = {&region, weight};
            sum += weight;
        }
    }
    int count = fading;
    if (root && sum < 1) parts[static_cast<std::size_t>(count++)] = {root, 1 - sum};
    Mixed out;
    out.any = count > 0;
    const float scale = sum > 1 ? 1 / sum : 1;
    float all = 0;
    out.fog = {.colour = {}, .amount = 0, .start = 0, .full = 0, .power = 0};
    for (int i = 0; i < count; ++i) {
        const Part &p = parts[static_cast<std::size_t>(i)];
        const float w = p.weight * scale;
        out.strength += p.region->intensity * w;
        out.fog.colour += p.region->fog.colour * w;
        out.fog.start += p.region->fog.start * w;
        out.fog.full += p.region->fog.full * w;
        out.fog.power += p.region->fog.power * w;
        all += w;
    }
    if (all > 0) {                                      // a lone region at its edge fades by its strength, not by its colour and distances
        out.fog.colour = out.fog.colour * (1 / all);
        out.fog.start /= all;
        out.fog.full /= all;
        out.fog.power /= all;
    }
    return out;
}

struct Choice {
    const char *name;
    float rain, snow;
    float fog;                                          // -1: the track's own
    float full;                                         // metres
    core::Vec3 fog_colour, tint;
    float sun;
};
constexpr Choice kChoices[] = {
    {"own", 0, 0, -1, 0, {}, {1, 1, 1}, 1},
    {"clear", 0, 0, 0, 0, {}, {1, 1, 1}, 1},
    {"mist", 0, 0, 0.95f, 350, {0.62f, 0.65f, 0.68f}, {0.95f, 0.97f, 1}, 0.15f},
    {"rain", 1, 0, 0.8f, 700, {0.42f, 0.45f, 0.49f}, {0.8f, 0.85f, 0.92f}, 0},
    {"snow", 0, 1, 0.85f, 500, {0.74f, 0.77f, 0.82f}, {0.95f, 0.98f, 1.05f}, 0},
    {"dusk", 0, 0, 0.6f, 1500, {0.34f, 0.24f, 0.28f}, {0.72f, 0.56f, 0.58f}, 0.8f},
};

} // namespace

Weather weather_at(const world::TrackScene &track, core::Vec3 position)
{
    Weather w;
    const Mixed fog = mix(track, world::WeatherKind::fog, position);
    if (fog.any) {
        w.fog = fog.fog;
        w.fog.amount = std::clamp(fog.strength, 0.0f, 1.0f);
    } else {
        w.fog = track.fog;
    }
    w.rain = std::clamp(mix(track, world::WeatherKind::rain, position).strength, 0.0f, 1.0f);
    w.snow = std::clamp(mix(track, world::WeatherKind::snow, position).strength, 0.0f, 1.0f);
    w.wind = std::clamp(mix(track, world::WeatherKind::wind, position).strength, 0.0f, 1.0f);
    return w;
}

int weather_choices() { return static_cast<int>(std::size(kChoices)); }
const char *weather_name(int choice) { return kChoices[std::clamp(choice, 0, weather_choices() - 1)].name; }

Weather choose_weather(const Weather &own, int choice)
{
    const Choice &c = kChoices[std::clamp(choice, 0, weather_choices() - 1)];
    if (c.fog < 0) return own;
    Weather w = own;
    w.fog = {.colour = c.fog_colour, .amount = c.fog, .start = c.fog > 0 ? 4.0f : own.fog.start, .full = c.fog > 0 ? c.full : own.fog.full, .power = 1};
    w.rain = c.rain;
    w.snow = c.snow;
    w.tint = c.tint;
    w.sun = c.sun;
    return w;
}

} // namespace app
