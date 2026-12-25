#include "import/world/cameras.h"

#include <algorithm>
#include <format>

namespace disc {
namespace {

constexpr std::uint32_t kCameras = 0x80034405, kCamera = 0x34450;
constexpr std::size_t kZoomBytes = 512;                 // a table of the angle by time; its first is taken
constexpr float kFarDistance = 10000;                   // the game's for the track
constexpr float kNarrowest = 1, kWidest = 120;          // degrees: one record says 200

enum CameraKind : int { kLooksAtCar = 0, kRidesWithCar = 1, kLooksAlongItsPoints = 2 };

struct Places {                                         // where a record keeps its counts and its points
    std::size_t counts, angle;
    bool has_look_points;
};

} // namespace

core::Result<std::vector<world::CameraHint>> read_cameras(const ChunkIndex &file, const GroundHeight &ground)
{
    std::vector<world::CameraHint> cameras;
    std::string error;
    for (const Chunk &list : file.all(kCameras))
        each_chunk(list, [&](const Chunk &chunk) {
            if (chunk.id != kCamera || !error.empty()) return;
            Record r(chunk.aligned(16));
            const int kind = r.s32(0);
            world::CameraHint hint;
            hint.name = r.text(4, 32);
            if (kind == kRidesWithCar) return;          // its points are the car's
            if (kind != kLooksAtCar && kind != kLooksAlongItsPoints) {
                error = std::format("camera {}: unknown kind {}", hint.name, kind);
                return;
            }
            const Places at = kind == kLooksAtCar ? Places{116, 160, false} : Places{76, 112, true};
            auto count = [&](std::size_t i) { return static_cast<std::size_t>(std::max(r.s32(at.counts + i * 4), 0)); };
            const std::size_t corners = count(0), faces = count(1), eyes = count(2), looks = at.has_look_points ? count(3) : 0;
            const std::size_t eye = at.angle + kZoomBytes, look = eye + eyes * 32, area = look + looks * 16 + faces * 16;
            hint.camera.fov_y = world::fov_y_from_4_3(std::clamp(r.f32(at.angle), kNarrowest, kWidest) * core::kDegree);
            hint.camera.far_distance = kFarDistance;
            hint.camera.position = r.vec3(eye);
            core::Vec3 target;
            if (looks > 0) {
                target = r.vec3(look);
            } else {                                    // the middle of the piece of road it is for
                for (std::size_t i = 0; i < corners; ++i) target += core::Vec3{r.f32(area + i * 8), r.f32(area + i * 8 + 4), 0};
                target = target * (corners > 0 ? 1.0f / static_cast<float>(corners) : 0.0f);
                target.z = ground.at({target.x, target.y}, hint.camera.position.z).value_or(hint.camera.position.z);
            }
            if (!r.good() || eyes == 0) {
                error = std::format("camera {}: cut short", hint.name);
                return;
            }
            hint.camera.forward = core::normalize(target - hint.camera.position);
            if (hint.camera.forward == core::Vec3{}) hint.camera.forward = {1, 0, 0};
            cameras.push_back(std::move(hint));
        });
    if (!error.empty()) return core::Error{error};
    return cameras;
}

} // namespace disc
