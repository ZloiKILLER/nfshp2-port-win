// The ground under a point: a track's triangles sorted into squares seen from above.
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "core/math.h"
#include "world/track.h"

namespace app {

struct GroundHit {
    core::Vec3 point;
    core::Vec3 normal;                                  // length 1, upwards
    std::uint8_t terrain = 0;
};

class GroundMap {
public:
    GroundMap() = default;
    explicit GroundMap(const std::vector<world::GroundTriangle> &triangles);

    // The highest ground at that x and y between `below` under and `above` over the point: a bridge and the road under it are two grounds.
    std::optional<GroundHit> under(core::Vec3 point, float above = 2, float below = 50) const;
    bool empty() const { return triangles_.empty(); }

private:
    struct Triangle {
        core::Vec3 a, b, c;
        std::uint8_t terrain;
    };
    static constexpr float kSquare = 8;                 // metres
    std::vector<Triangle> triangles_;                   // only what can be stood on
    core::Vec2 low_;
    int columns_ = 0, rows_ = 0;
    std::vector<std::uint32_t> first_;                  // by square: where its list begins in listed_
    std::vector<std::uint32_t> listed_;
};

} // namespace app
