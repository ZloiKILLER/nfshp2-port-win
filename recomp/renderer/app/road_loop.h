// The way round a track for a car that only shows itself: found by following the asphalt from the start line, for a track's description has no
// list of the road's points.
#pragma once
#include <vector>

#include "app/ground_map.h"
#include "core/math.h"

namespace app {

class RoadLoop {
public:
    RoadLoop() = default;
    // Points one after another, not further apart than a few metres. `closed`: the last one leads to the first.
    RoadLoop(std::vector<core::Vec3> points, bool closed);

    bool empty() const { return points_.size() < 2; }
    bool closed() const { return closed_; }
    float length() const { return length_; }            // metres

    struct Place {
        core::Vec3 position;
        float heading = 0;                              // radians
        float curvature = 0;                            // 1 / the turn's radius, positive to the left
    };
    Place at(float distance) const;                     // from the first point. A closed way goes round again, an open one straight on
    struct Spot {
        float at = 0;                                   // metres along the way; before an open one's beginning: negative
        float beside = 0;                               // metres to the left of it
    };
    Spot nearest(core::Vec3 position) const;            // the place of the way nearest to it
    float between(float from, float to) const;          // metres forward from one to the other, the shorter way round: behind is negative

    const std::vector<core::Vec3> &points() const { return points_; }

private:
    std::vector<core::Vec3> points_;                    // kSpacing apart
    float spacing_ = 1;
    float length_ = 0;
    bool closed_ = false;
};

// `start`: on the road, x the way to go. Empty if there is no road under it or it ends at once.
RoadLoop find_road(const GroundMap &ground, const core::Affine &start);

} // namespace app
