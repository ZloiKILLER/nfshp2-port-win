// A ride as after the keys 1, 2 and F, with nothing drawn: does the camera stay above the road and by its car, does a car drive through another?
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "app/staged.h"

namespace app {

struct RideFound {
    double seconds = 0;
    float farthest = 0;                                 // of the camera from its car, metres
    float lowest = 0;                                   // of the camera above the ground
    int through = 0;                                    // steps in which a driving car was inside another one
    bool good() const { return seconds > 0 && farthest < 12 && lowest > 0.4f && through == 0; }
};

// `track` needs its scene's start grid, its ground, road and plan. `cars`: names, and as many cars that may be the same.
RideFound try_ride(std::unique_ptr<StagedTrack> track, const std::vector<std::string> &cars, const std::vector<CarShape> &shapes, double seconds);

} // namespace app
