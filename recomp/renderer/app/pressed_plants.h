// Plants that give way under a car: pressed to the ground, they lie for a while, rise and can be pressed again. The game threw such a plant into
// the air and took it away for the rest of the race. Its authors had begun this (FernFlattener, cut before the release); the numbers are theirs.
#pragma once
#include <cstddef>
#include <vector>

#include "core/math.h"

namespace app {

// Whether a car is on a plant, as seen from above. car: x ahead, y to the left, the origin on the ground in the middle of it.
bool car_on_plant(const core::Affine &car, float half_length, float half_width, core::Vec3 foot, float radius);

// All of a track's. Everything goes by the world's clock and by nothing else: slow motion slows them, and a replay shows them as they were.
class PressedPlants {
public:
    void stand_all(std::size_t count);  // a race begins
    // The clock, seconds. Back: a replay is shown, and what was after that has not been yet. On again to where it was left: all of it has.
    void go_to(float now);
    bool touch(std::size_t plant);      // there is something on it now. True: that has just come
    float height(std::size_t plant) const;              // 1: it stands, 0.25: it lies; on its way a little more and less

private:
    struct Touch {
        float begin, end;
    };
    std::vector<std::vector<Touch>> touches_, kept_;    // by plant, in their order; those of the moment the replay was called in
    float now_ = 0, kept_at_ = -1;
};

} // namespace app
