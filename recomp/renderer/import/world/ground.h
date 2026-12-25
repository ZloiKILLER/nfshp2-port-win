// The surface cars drive on, and how high it is at a place.
#pragma once
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "core/result.h"
#include "import/world/chunk_index.h"
#include "import/world/track_report.h"
#include "world/track.h"

namespace disc {

core::Result<std::vector<world::GroundTriangle>> read_ground(const ChunkIndex &file, TrackReport &report);

// The game's rule: the highest ground not more than a metre above the height one is at; if there is none, the lowest above it.
class GroundHeight {
public:
    explicit GroundHeight(const std::vector<world::GroundTriangle> &ground);
    std::optional<float> at(core::Vec2 place, float near_height) const;
    std::optional<float> highest(core::Vec2 place) const;

private:
    std::vector<float> heights(core::Vec2 place) const;                // of every layer there

    const std::vector<world::GroundTriangle> &ground_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells_;
};

} // namespace disc
