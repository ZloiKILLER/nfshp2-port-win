#include "app/ground_map.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "core/geometry.h"

namespace app {
namespace {

float cross(core::Vec2 a, core::Vec2 b) { return a.x * b.y - a.y * b.x; }
core::Vec2 flat(core::Vec3 v) { return {v.x, v.y}; }

} // namespace

GroundMap::GroundMap(const std::vector<world::GroundTriangle> &triangles)
{
    core::Aabb all;
    for (const world::GroundTriangle &t : triangles) {
        if (t.wall || t.from_below) continue;
        const auto &[a, b, c] = t.points;
        if (std::abs(cross(flat(b) - flat(a), flat(c) - flat(a))) < 1e-6f) continue;    // seen from above it is a line
        triangles_.push_back({a, b, c, t.terrain});
        for (core::Vec3 p : t.points) all.add(p);
    }
    if (triangles_.empty()) return;
    low_ = flat(all.low);
    columns_ = static_cast<int>((all.high.x - all.low.x) / kSquare) + 1;
    rows_ = static_cast<int>((all.high.y - all.low.y) / kSquare) + 1;

    // Counted first, then filled: two passes over the same squares.
    auto each_square = [&](const Triangle &t, auto &&use) {
        const auto [x0, x1] = std::minmax({t.a.x, t.b.x, t.c.x});
        const auto [y0, y1] = std::minmax({t.a.y, t.b.y, t.c.y});
        for (int y = static_cast<int>((y0 - low_.y) / kSquare); y <= static_cast<int>((y1 - low_.y) / kSquare); ++y)
            for (int x = static_cast<int>((x0 - low_.x) / kSquare); x <= static_cast<int>((x1 - low_.x) / kSquare); ++x)
                use(static_cast<std::size_t>(y) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(x));
    };
    first_.assign(static_cast<std::size_t>(columns_) * static_cast<std::size_t>(rows_) + 1, 0);
    for (const Triangle &t : triangles_) each_square(t, [&](std::size_t s) { ++first_[s + 1]; });
    for (std::size_t s = 1; s < first_.size(); ++s) first_[s] += first_[s - 1];
    listed_.resize(first_.back());
    std::vector<std::uint32_t> next(first_.begin(), first_.end() - 1);
    for (std::uint32_t i = 0; i < triangles_.size(); ++i) each_square(triangles_[i], [&](std::size_t s) { listed_[next[s]++] = i; });
}

std::optional<GroundHit> GroundMap::under(core::Vec3 p, float above, float below) const
{
    if (triangles_.empty() || p.x < low_.x || p.y < low_.y) return std::nullopt;
    const int column = static_cast<int>((p.x - low_.x) / kSquare), row = static_cast<int>((p.y - low_.y) / kSquare);
    if (column >= columns_ || row >= rows_) return std::nullopt;
    const std::size_t square = static_cast<std::size_t>(row) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(column);
    std::optional<GroundHit> best;
    for (std::uint32_t i = first_[square]; i < first_[square + 1]; ++i) {
        const Triangle &t = triangles_[listed_[i]];
        const core::Vec2 at = flat(p), a = flat(t.a), b = flat(t.b), c = flat(t.c);
        const float whole = cross(b - a, c - a), u = cross(b - at, c - at) / whole, v = cross(c - at, a - at) / whole, w = 1 - u - v;
        constexpr float kEdge = -1e-4f;                 // two neighbours meet without a gap
        if (u < kEdge || v < kEdge || w < kEdge) continue;
        const float z = t.a.z * u + t.b.z * v + t.c.z * w;
        if (z > p.z + above || z < p.z - below || (best && z <= best->point.z)) continue;
        core::Vec3 n = core::normalize(core::cross(t.b - t.a, t.c - t.a));
        if (n.z < 0) n = -n;
        best = GroundHit{{p.x, p.y, z}, n, t.terrain};
    }
    return best;
}

} // namespace app
