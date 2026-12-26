#include "render/view_math.h"

#include <cmath>

#include "core/geometry.h"

namespace render {
namespace {

void finish(ViewMath &m)
{
    const float n = m.camera.near_distance, f = m.camera.far_distance;
    const Mat4 turn{{m.axes.right.x, m.axes.down.x, m.axes.ahead.x, 0}, {m.axes.right.y, m.axes.down.y, m.axes.ahead.y, 0}, {m.axes.right.z, m.axes.down.z, m.axes.ahead.z, 0}, {0, 0, 0, 1}};
    const Mat4 project{{1 / m.tan_x, 0, 0, 0}, {0, 1 / m.tan_y, 0, 0}, {m.shift.x, m.shift.y, -n / (f - n), 1}, {0, 0, f * n / (f - n), 0}};           // world::projection_matrix
    m.to_clip = project * turn;
    m.depth_line = {(f - n) / (f * n), 1 / f, f * n / (f - n), -n / (f - n)};
}

Vec4 fog_curve(const world::Fog &fog)
{
    if (fog.amount <= 0 || fog.full <= fog.start || fog.start <= 0) return {0, 0, 1, 0};
    return {1 / fog.start, 1 / (1 / fog.start - 1 / fog.full), fog.power, fog.amount};
}

} // namespace

ViewMath math_of(const View &view, float fraction, float aspect)
{
    ViewMath m;
    m.camera = view.cut ? view.current : world::between(view.previous, view.current, fraction);
    m.axes.ahead = core::normalize(m.camera.forward);
    m.axes.right = core::normalize(core::cross(m.axes.ahead, m.camera.up));
    m.axes.down = core::cross(m.axes.ahead, m.axes.right);
    m.tan_y = std::tan(m.camera.fov_y * 0.5f);
    m.tan_x = m.tan_y * aspect / view.stretch * (view.mirrored ? -1.0f : 1.0f);
    m.shift = {view.shift, 0};
    m.layer = view.layer;
    m.farthest = view.farthest;
    m.lines = view.lines;
    finish(m);
    return m;
}

ViewMath with_near(const ViewMath &from, float near_distance)
{
    ViewMath m = from;
    m.camera.near_distance = near_distance;
    finish(m);
    return m;
}

ViewMath shifted(const ViewMath &from, Vec2 by)
{
    ViewMath m = from;
    m.shift += by;
    finish(m);
    return m;
}

Vec4 row_along(const ViewMath &m, Extent picture, Vec3 v, Vec3 from)
{
    const float r = core::dot(m.axes.right, v) * m.tan_x, d = core::dot(m.axes.down, v) * m.tan_y, e = core::dot(from, v);
    return {r * 2 / static_cast<float>(picture.width), d * 2 / static_cast<float>(picture.height), e * m.depth_line.x,
            core::dot(m.axes.ahead, v) - r * (1 + m.shift.x) - d * (1 + m.shift.y) + e * m.depth_line.y};
}

std::uint32_t cube_layer(ReflectionFace face)           // the car's forward is the cube's +x, its left +y, its up +z
{
    switch (face) {
    case ReflectionFace::forward: return 0;
    case ReflectionFace::back: return 1;
    case ReflectionFace::left: return 2;
    case ReflectionFace::right: return 3;
    case ReflectionFace::up: return 4;
    case ReflectionFace::down: return 5;
    }
    return 0;
}

core::Affine car_axes(ReflectionFace face, const world::Camera &camera)
{
    const Vec3 f = core::normalize(camera.forward), u = core::normalize(camera.up);
    Vec3 x, y, z;
    switch (face) {
    case ReflectionFace::forward: x = f, z = u, y = core::cross(z, x); break;
    case ReflectionFace::back: x = -f, z = u, y = core::cross(z, x); break;
    case ReflectionFace::left: y = f, z = u, x = core::cross(y, z); break;
    case ReflectionFace::right: y = -f, z = u, x = core::cross(y, z); break;
    case ReflectionFace::up: z = f, x = -u, y = core::cross(z, x); break;
    case ReflectionFace::down: z = -f, x = u, y = core::cross(z, x); break;
    }
    return {x, y, z, {}};
}

ViewMath math_of_face(const View &view, bool latest_only, float fraction)
{
    ViewMath m;
    m.camera = view.cut || latest_only ? view.current : world::between(view.previous, view.current, fraction);
    const core::Affine car = car_axes(view.face, m.camera);
    const Vec3 x = car.x, y = car.y, z = car.z;
    switch (view.face) {                                // a cube's pictures as Vulkan reads them: right and down on each
    case ReflectionFace::forward: m.axes = {-z, -y, x}; break;
    case ReflectionFace::back: m.axes = {z, -y, -x}; break;
    case ReflectionFace::left: m.axes = {x, z, y}; break;
    case ReflectionFace::right: m.axes = {x, -z, -y}; break;
    case ReflectionFace::up: m.axes = {x, -y, z}; break;
    case ReflectionFace::down: m.axes = {-x, -y, -z}; break;
    }
    m.tan_x = m.tan_y = 1;
    m.layer = view.layer;
    m.farthest = view.farthest;
    m.lines = view.lines;
    finish(m);
    return m;
}

ViewData view_data(const ViewMath &m, const world::Fog &fog, Extent picture, float fraction, double seconds, const AroundAxes &around)
{
    ViewData v;
    v.to_clip = m.to_clip;
    v.right = core::vec4(m.axes.right, fraction);
    v.down = core::vec4(m.axes.down, 0);
    v.ahead = core::vec4(m.axes.ahead, 0);
    v.eye = core::vec4(m.camera.position, static_cast<float>(std::fmod(seconds, 4096.0)));
    v.fog_color = core::vec4(fog.colour, 0);
    v.fog_curve = fog_curve(fog);
    v.depth_line = m.depth_line;
    const float w = static_cast<float>(picture.width), h = static_cast<float>(picture.height);
    v.picture = {w, h, 1 / w, 1 / h};
    v.spread = {m.tan_x, m.tan_y, 0, 2 * m.tan_y / (m.lines > 0 ? m.lines : h)};               // w: one over the focal length, in lines
    v.around_right = core::vec4(around.camera.right, 0);
    v.around_down = core::vec4(around.camera.down, 0);
    v.around_ahead = core::vec4(around.camera.ahead, 0);
    v.cube_right = core::vec4(around.in_cube.right, static_cast<float>(around.by));
    v.cube_down = core::vec4(around.in_cube.down, 0);
    v.cube_ahead = core::vec4(around.in_cube.ahead, 0);
    v.layer = {m.layer.part, m.layer.flat, static_cast<float>(m.layer.least), 0};
    v.looks = core::vec4(m.looks, 0);
    return v;
}

CullView cull_view(const ViewMath &m, Extent picture, std::uint32_t pyramid_levels)
{
    CullView v;
    v.to_clip = m.to_clip;
    const core::Frustum f = core::frustum_of(m.to_clip);
    for (std::size_t i = 0; i < 6; ++i) v.planes[i] = core::vec4(f.planes[i].normal, f.planes[i].distance);
    if (m.farthest > 0) v.planes[5] = core::vec4(-m.axes.ahead, m.farthest);                // the far one of core::Frustum
    v.eye = core::vec4(m.camera.position, 0);
    v.picture = {static_cast<float>(picture.width), static_cast<float>(picture.height), static_cast<float>(pyramid_levels), 0};
    v.layer = {m.layer.part, m.layer.flat, 0, 0};
    return v;
}

} // namespace render
