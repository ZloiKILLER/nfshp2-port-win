// F: the camera flies along with a car. It keeps its own place on the road: so many metres along the way behind the car or before it, and
// beside and above the way there. (On a stiff arm behind the car it would swing into the trees in a bend and under the road behind a hill.)
#pragma once
#include "app/free_camera.h"
#include "app/ground_map.h"
#include "app/road_loop.h"

namespace app {

class RideAlong {
public:
    static constexpr float kInSight = 15;               // metres: from farther off the camera jumps to behind the car first
    static constexpr float kAboveGround = 0.5f;         // metres it keeps at least

    // The camera stays where it is if the car is near.
    void begin(const RoadLoop &road, const GroundMap &ground, RoadLoop::Spot car, FreeCamera &camera);
    // The car went from `before` to `now`. After the camera's own step: the player may fly about meanwhile.
    void step(const RoadLoop &road, const GroundMap &ground, RoadLoop::Spot before, RoadLoop::Spot now, FreeCamera &camera);

private:
    float ahead_ = 0;                                   // of the car, along the way
};

} // namespace app
