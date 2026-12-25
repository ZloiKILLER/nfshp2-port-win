#include "import/world/ground.h"

#include <algorithm>

namespace disc {
namespace {

constexpr std::uint32_t kPolygons = 0x34132;
constexpr std::size_t kPolygonBytes = 32;
constexpr float kCell = 24;                             // metres
constexpr float kLeastArea = 1e-6f;
constexpr float kOnEdge = -1e-3f;                       // a point on the edge of two triangles must not fall between them

enum PolygonBit : unsigned { kEndlessUp = 1, kWall = 2, kFourTimesHigher = 4, kFromBelow = 8, kFourCorners = 16, kKnownBits = 31 };

std::uint64_t cell_of(float x, float y)
{
    auto part = [](float v) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(core::to_int(std::floor(v / kCell)))); };
    return part(x) << 32 | part(y);
}

core::Vec3 corner(Record &r, std::size_t at, std::size_t i, unsigned bits)
{
    // z counts 1/256 of a metre from a whole one; the sum is one of 32 bits and wraps
    const std::uint32_t up = (static_cast<std::uint32_t>(r.s16(at + 24 + i * 2)) << 8) + (static_cast<std::uint32_t>(r.s16(at + 4)) << 16);
    const float z = static_cast<float>(static_cast<std::int32_t>(up)) / 65536.0f;
    return {static_cast<float>(r.s16(at + 8 + i * 2)) / 8.0f, static_cast<float>(r.s16(at + 16 + i * 2)) / 8.0f, bits & kFourTimesHigher ? z * 4.0f : z};
}

} // namespace

core::Result<std::vector<world::GroundTriangle>> read_ground(const ChunkIndex &file, TrackReport &report)
{
    std::vector<world::GroundTriangle> ground;
    for (const Chunk &chunk : file.all(kPolygons)) {
        Record r(chunk.body);
        for (std::size_t at = 0; at + kPolygonBytes <= r.size(); at += kPolygonBytes) {
            const unsigned bits = r.u8(at + 3);
            report.unknown_ground_bits += (bits & ~static_cast<unsigned>(kKnownBits)) != 0;
            std::array<core::Vec3, 4> corners;
            for (std::size_t i = 0; i < 4; ++i) corners[i] = corner(r, at, i, bits);
            for (std::size_t second = 1; second < (bits & kFourCorners ? 3u : 2u); ++second) {
                world::GroundTriangle t;
                t.points = {corners[0], corners[second], corners[second + 1]};
                t.terrain = r.u8(at + 2);
                t.wall = (bits & kWall) != 0;
                t.from_below = (bits & kFromBelow) != 0;
                t.endless_up = t.wall && (bits & kEndlessUp) != 0;
                const core::Vec3 n = core::cross(t.points[1] - t.points[0], t.points[2] - t.points[0]);
                if (core::length(n) < kLeastArea) {
                    ++report.flat_ground;
                    continue;
                }
                // the front of a floor is above it, that of a ceiling below; the file has both ways round
                if (!t.wall && (n.z < 0) != t.from_below) std::swap(t.points[1], t.points[2]);
                ground.push_back(t);
            }
        }
    }
    if (ground.empty()) return core::Error{"no ground"};
    return ground;
}

GroundHeight::GroundHeight(const std::vector<world::GroundTriangle> &ground) : ground_(ground)
{
    for (std::uint32_t i = 0; i < ground.size(); ++i) {
        const world::GroundTriangle &t = ground[i];
        if (t.wall || t.from_below) continue;
        core::Aabb box;
        for (core::Vec3 p : t.points) box.add(p);
        const float left = std::floor(box.low.x / kCell) * kCell, low = std::floor(box.low.y / kCell) * kCell;
        for (float x = left; x <= box.high.x; x += kCell)
            for (float y = low; y <= box.high.y; y += kCell) cells_[cell_of(x, y)].push_back(i);
    }
}

std::vector<float> GroundHeight::heights(core::Vec2 place) const
{
    std::vector<float> found;
    const auto cell = cells_.find(cell_of(place.x, place.y));
    if (cell == cells_.end()) return found;
    for (std::uint32_t i : cell->second) {
        const std::array<core::Vec3, 3> &p = ground_[i].points;
        auto side = [&](core::Vec3 a, core::Vec3 b) { return (b.x - a.x) * (place.y - a.y) - (b.y - a.y) * (place.x - a.x); };
        if (side(p[0], p[1]) < kOnEdge || side(p[1], p[2]) < kOnEdge || side(p[2], p[0]) < kOnEdge) continue;
        const core::Vec3 n = core::cross(p[1] - p[0], p[2] - p[0]);
        found.push_back(p[0].z - (n.x * (place.x - p[0].x) + n.y * (place.y - p[0].y)) / n.z);
    }
    return found;
}

std::optional<float> GroundHeight::at(core::Vec2 place, float near_height) const
{
    std::optional<float> below, above;
    for (float z : heights(place)) {
        if (z < near_height + 1.0f) below = below ? std::max(*below, z) : z;
        else above = above ? std::min(*above, z) : z;
    }
    return below ? below : above;
}

std::optional<float> GroundHeight::highest(core::Vec2 place) const
{
    const std::vector<float> all = heights(place);
    return all.empty() ? std::nullopt : std::optional<float>(*std::max_element(all.begin(), all.end()));
}

} // namespace disc
