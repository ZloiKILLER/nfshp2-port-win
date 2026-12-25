#include "render/ground_shades.h"

#include <vector>

namespace render {
namespace {

constexpr float kFades = 0.25f;                         // the part of the box, at its top and its bottom, over which the picture fades

} // namespace

void lay_ground_shades(DrawnFrame &frame, Commands &commands, const Step &step, float fraction, const ViewMath &view, Extent picture, std::uint8_t here)
{
    if (step.ground_shades.empty()) return;
    static constexpr std::uint16_t kBox[36] = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};
    std::vector<Vec4> corners;
    std::vector<GroundShadeRecord> records;
    std::vector<const TextureWindow *> windows;
    std::vector<std::uint16_t> indices;
    for (std::size_t i = 0; i < 36; ++i) indices.push_back(kBox[view.tan_x < 0 ? i / 3 * 3 + (2 - i % 3) : i]);         // a mirrored picture turns the faces round
    const Vec3 eye = view.camera.position;
    const float w = static_cast<float>(picture.width), h = static_cast<float>(picture.height);
    for (const GroundShadePlan &p : step.ground_shades) {
        const GroundShade &s = p.shade;
        if ((s.views & here) == 0) continue;
        const core::Affine at = core::between(s.previous, s.current, fraction);
        const Vec3 size = s.box.high - s.box.low, from = eye - at.point(s.box.low);
        // of the homogeneous place (direction, one over the distance ahead), which is linear in the pixel and its depth
        auto row = [&](Vec3 axis, float length) {
            const Vec3 v = axis * (1 / (core::dot(axis, axis) * length));
            const float r = core::dot(view.axes.right, v) * view.tan_x, d = core::dot(view.axes.down, v) * view.tan_y, e = core::dot(from, v);
            return Vec4{r * 2 / w, d * 2 / h, e * view.depth_line.x, core::dot(view.axes.ahead, v) - r - d + e * view.depth_line.y};
        };
        GroundShadeRecord r;
        r.row0 = row(at.x, size.x);
        r.row1 = row(at.y, size.y);
        r.row2 = row(at.z, size.z);
        r.row3 = {0, 0, view.depth_line.x, view.depth_line.y};
        r.look = {s.strength, 1 - kFades, kFades, 0};
        r.texture = p.texture;
        records.push_back(r);
        windows.push_back(&p.window);
        for (int i = 0; i < 8; ++i) {
            const Vec3 corner{(i & 1) != 0 ? s.box.high.x : s.box.low.x, (i & 2) != 0 ? s.box.high.y : s.box.low.y, (i & 4) != 0 ? s.box.high.z : s.box.low.z};
            corners.push_back(view.to_clip * core::vec4(at.point(corner) - eye, 1));
        }
    }
    if (records.empty()) return;
    const Slice vertices = frame.memory.put(std::span<const Vec4>(corners)), index = frame.memory.put(std::span<const std::uint16_t>(indices)),
                record = frame.memory.put(std::span<const GroundShadeRecord>(records));
    if (!vertices.buffer || !index.buffer || !record.buffer) return;
    commands.bind(Pipe::ground_shade);
    const BufferPlace buffers[] = {vertices.place(), record.place()};
    commands.vertices(buffers);
    commands.indices(index.place(), false);
    commands.depth(true, false);
    commands.stencil(true, 0);          // on no car
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        commands.bind(*windows[i]);
        commands.draw_indexed(36, 0, static_cast<std::int32_t>(i * 8), i);
    }
}

} // namespace render
