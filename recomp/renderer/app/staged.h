// A track and a car read from the disc, on the card and ready to be shown.
#pragma once
#include <string>

#include "app/car_pose.h"
#include "app/ground_map.h"
#include "app/road_driver.h"
#include "app/road_loop.h"
#include "render/frame.h"
#include "world/car.h"
#include "world/sound.h"
#include "world/track.h"

namespace app {

struct StagedTrack {
    world::TrackScene scene;                            // pixels and vertices are gone: they are on the card
    world::LibraryId library;
    render::SceneryId scenery;
    GroundMap ground;
    RoadLoop road;                                      // may be empty: then no car drives here
    SpeedPlan plan;
    world::SoundBank sounds;                            // of its surroundings; empty if the disc has none for it
    double seconds = 0;                                 // it took to load
};

struct StagedCar {
    world::CarModel model;                              // the same
    world::LibraryId library;
    CarShape shape;
};

} // namespace app
