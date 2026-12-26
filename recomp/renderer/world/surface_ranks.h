// Which of two surfaces that lie in one plane is on top. Where their depths are the same but for the last bits, each pixel would show one or
// the other, and another one as soon as the camera moves: the higher rank is drawn a hair nearer (render::DrawFlag, kRankShift).
#pragma once
#include <cstdint>
#include <vector>

#include "world/instance.h"

namespace world {

inline constexpr int kHighestRank = 15;

struct SurfaceRanks {
    std::vector<std::uint32_t> first;   // by instance: where in `ranks` its model begins; kNone: all of it is 0. Empty: everything is
    std::vector<std::uint8_t> ranks;    // by submesh, the nearest LOD's first, then the next one's
};

} // namespace world
