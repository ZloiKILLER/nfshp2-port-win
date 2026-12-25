// The weather at a point of the track: the data's balls of fog, rain, snow and wind blended as the game does it.
#pragma once
#include "core/math.h"
#include "world/environment.h"
#include "world/track.h"

namespace app {

struct Weather {
    world::Fog fog;
    float rain = 0, snow = 0, wind = 0;                 // 0..1
    core::Vec3 tint{1, 1, 1};                           // of the whole picture
    float sun = 1;                                      // how much of it comes through
};
Weather weather_at(const world::TrackScene &track, core::Vec3 position);

// What the player may choose instead, to judge a track in another weather. 0: the track's own.
int weather_choices();
const char *weather_name(int choice);
Weather choose_weather(const Weather &own, int choice);

} // namespace app
