// Drives a car round a RoadLoop: as fast as the bends let it, braking before them, standing on the ground with all four wheels.
#pragma once
#include <vector>

#include "app/car_pose.h"
#include "app/ground_map.h"
#include "app/road_loop.h"

namespace app {

// How fast one may go at each metre of the way.
class SpeedPlan {
public:
    SpeedPlan() = default;
    explicit SpeedPlan(const RoadLoop &road);
    float at(float distance) const;                     // metres a second

private:
    std::vector<float> speeds_;
    float length_ = 0;
    bool closed_ = false;
};

class RoadDriver {
public:
    explicit RoadDriver(RoadLoop::Spot from) : distance_(from.at), beside_(from.beside), lane_(from.beside) {}      // at a stand

    void keep_to(float lane) { lane_ = lane; }          // metres to the left of the way's middle: it goes over there by and by

    void step(const RoadLoop &road, const SpeedPlan &plan, const GroundMap &ground, const CarShape &shape, double seconds);
    const CarPose &pose() const { return pose_; }
    bool jumped() const { return jumped_; }             // at the end of an open way: back to its beginning
    float speed() const { return speed_; }
    RoadLoop::Spot spot() const { return {distance_, beside_}; }

private:
    float distance_ = 0, beside_ = 0;
    float lane_ = 0, crossing_ = 0;                     // crossing: metres to the left a metre ahead
    float speed_ = 0;
    float steer_ = 0;
    bool braking_ = false, jumped_ = true, begun_ = false;
    CarPose pose_;
};

} // namespace app
