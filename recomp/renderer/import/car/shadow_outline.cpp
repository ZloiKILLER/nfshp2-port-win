#include "import/car/shadow_outline.h"

#include "import/common/chunks.h"

namespace disc {
namespace {

constexpr std::uint32_t kShapes = 0x80034020, kShapeHeader = 0x34021, kShapePoints = 0x34024;
constexpr std::size_t kPointBytes = 20;
constexpr core::Vec3 kNarrower{0.85f, 0.85f, 1.0f};     // the shape is the one cars collide by: a little larger than the car
constexpr float kLift = 0.275f;
constexpr core::Aabb kAnyCar{{-2.217f, -0.971f, -0.2f}, {2.165f, 0.971f, 0.624f}};

} // namespace

std::vector<core::Vec3> read_shadow_outline(std::span<const std::byte> geometry, const CarRecord &car)
{
    std::vector<core::Vec3> points;
    auto place = [](core::Vec3 p) { return p * kNarrower + core::Vec3{0, 0, kLift}; };
    each_chunk(geometry, [&](const Chunk &shapes) {
        if (shapes.id != kShapes) return;
        bool mine = false;
        each_chunk(shapes, [&](const Chunk &chunk) {    // each shape: its header, then its points
            if (chunk.id == kShapeHeader) mine = Record(chunk.aligned(16)).hash(48) == core::name_hash(car.models + "_CV");
            if (chunk.id != kShapePoints || !mine) return;
            Record r(chunk.aligned(16));
            for (std::size_t at = 0; at + kPointBytes <= r.size(); at += kPointBytes) points.push_back(place(r.vec3(at + 4) - car.center_of_gravity));
        });
    });
    if (points.empty())
        for (int corner = 0; corner < 8; ++corner)
            points.push_back(place({corner & 1 ? kAnyCar.high.x : kAnyCar.low.x, corner & 2 ? kAnyCar.high.y : kAnyCar.low.y,
                                    corner & 4 ? kAnyCar.high.z : kAnyCar.low.z}));
    return points;
}

} // namespace disc
