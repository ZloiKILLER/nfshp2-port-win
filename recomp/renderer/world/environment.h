// Sky, sun, fog and weather.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "core/math.h"
#include "core/name.h"
#include "world/ids.h"

namespace world {

// What is nearer to the camera than this the game's fog covers as if it were there.
inline constexpr float kFogFromHere = 4;

// The game's fog: none up to `start`, then growing evenly in 1 / distance up to `full`. Smooth: no steps.
struct Fog {                            // four numbers for the game's table: they are at most 0.03 of the cover off it
    core::Vec3 colour;                  // 0..1
    float amount = 0;                   // of the fog where it is fullest, 0..1; 0: no fog
    float start = 1;                    // metres ahead of the camera
    float full = 1000;
    float power = 1;                    // the curve between them
};

// How much of the fog's colour covers what is `ahead` metres in front of the camera (along its forward). The shader does the same sum.
inline float fog_cover(const Fog &f, float ahead)
{
    ahead = std::max(ahead, kFogFromHere);
    if (ahead <= f.start || f.full <= f.start) return 0.0f;
    const float t = (1.0f / f.start - 1.0f / ahead) / (1.0f / f.start - 1.0f / f.full);
    return f.amount * std::pow(std::clamp(t, 0.0f, 1.0f), f.power);
}

enum class WeatherKind : std::uint8_t { rain, fog, snow, wind };

// A ball of weather. Its strength is `intensity` within falloff_start of the middle and falls to 0 at `radius`.
struct WeatherRegion {
    std::string name, group;
    core::NameHash hash, group_hash;
    WeatherKind kind = WeatherKind::fog;
    core::Vec3 position;
    float radius = 0;
    float falloff_start = 0;
    float intensity = 0;
    Fog fog;                            // kind fog; amount left at 1
};

struct SunLayer {                       // a picture laid over the sun's place on the screen
    TextureId texture;
    TextureId texture_past_white;       // shown instead by a screen that shows more than white; none: the same
    bool adds = true;                   // else blended by alpha
    core::Vec4 colour{1, 1, 1, 1};
    float intensity = 1;
    core::Vec2 size;                    // its width and its height, parts of the picture's height
    core::Vec2 offset;                  // from the sun, as a part of the picture's height
    float angle = 0;                    // radians
    float sweep = 0;                    // radians it turns as the sun crosses the picture, `angle` being the middle's
    bool behind_all = false;            // hidden by what stands before the sun; else it lies over everything
};

struct Sun {
    bool present = false;
    core::Vec3 position;                // where it is drawn: a point far away in the world
    core::Vec3 shadow_position;         // where cars' shadows fall away from
    core::Vec2 spot;                    // half of the place round it that is looked at, parts of the picture's height: it shines by how much
                                        // of that nothing stands before
    std::vector<SunLayer> layers;
};

// The light stored with a track, for objects that are lit as they pass. A LightRig is made of these.
enum class TrackLightKind : std::uint8_t { ambient, lamp };

struct TrackLight {
    std::string name;
    TrackLightKind kind = TrackLightKind::lamp;
    bool ambient_adds = false;          // an ambient light that is mixed in by its influence, not one that sets the ground tone
    core::Vec3 colour;                  // 1: full
    float intensity = 1;
    core::Vec3 position;
    core::Vec3 direction;
    float fade_start = 0;               // metres: full influence up to here, none at `reach`
    float reach = 0;
};

// The three pictures the glow of lamps is drawn with.
enum class GlowPicture : std::uint8_t { inner, outer, glow };
inline constexpr int kGlowPictureCount = 3;

// A glow drawn at a lamp.
struct LightFlare {
    std::string name;
    core::NameHash hash;
    int type = 0;                       // the game's kinds of glow: size and colour by kind
    int flags = 0;
    bool enabled = true;
    core::Vec3 position;
    core::Vec3 direction;               // zero: seen from everywhere
};

} // namespace world
