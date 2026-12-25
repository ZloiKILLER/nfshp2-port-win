// The game's rules for the light on a thing that moves: which of the track's lights it gets and where its shadow falls away from.
#pragma once
#include "core/math.h"
#include "world/instance.h"
#include "world/track.h"

namespace app {

world::LightRig light_at(const world::TrackScene &track, core::Vec3 position);

// How dark a car's shadows are: 0 in a tunnel, the most in the open.
struct ShadowStrength {
    float cast = 0;                     // the one that falls away from the light
    float under = 0;                    // the soft one on the ground under the car, there at any light
};
ShadowStrength shadow_strength(const world::LightRig &light);

// The sun gives no shadow under a tunnel's roof. strength: the shadow's in the open light; roofed: how much of the car has a roof straight
// over it, 0..1; lamp: metres to the nearest of the track's tunnel lamps, which tell a tunnel from a bridge.
float sun_in_tunnel(float strength, float roofed, float lamp);
// What `roofed` is taken for where the ground round the car is not known: the track's lights take a part of the sunlight in its tunnels.
float roofed_by_light(float sunlight);

// How far past a car's middle its shadow goes, metres (render::Shadow::reach): under a bridge or behind a wall it is gone.
float shadow_reach(const core::Aabb &bounds);

// The point a car's shadow falls away from. A low sun is lifted, so that no shadow is longer than about twice the car's height.
core::Vec3 shadow_light(const world::TrackScene &track, core::Vec3 position);

} // namespace app
