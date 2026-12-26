// A camera, and the one set of rules for turning it into matrices: the program and the renderer must agree on them.
//   view space: x right, y down, z ahead (right-handed). clip space: Vulkan's, x right, y down, depth 1 at near_distance, 0 at far_distance
//   (reversed: the card's 32-bit float depth is then fine far away). Triangles counter-clockwise from the front stay
//   VK_FRONT_FACE_COUNTER_CLOCKWISE.
#pragma once
#include <algorithm>

#include "core/geometry.h"
#include "core/math.h"

namespace world {

struct Camera {
    core::Vec3 position;
    core::Vec3 forward{1, 0, 0};
    core::Vec3 up{0, 0, 1};
    float fov_y = 0.92f;                // the whole angle from the picture's top to its bottom, radians. The data gives the angle across a
                                        // 4:3 picture: see fov_y_from_4_3
    float near_distance = 0.5f;         // metres
    float far_distance = 5000.0f;
    // Depth of field goes by one over the distance, in 1 / metres: sharp from focus_near down to focus_far, and all soft where it is
    // focus_fade more than the one or less than the other. focus_fade 0: everything is sharp.
    float focus_near = 0, focus_far = 0, focus_fade = 0;
    float share = 1;                    // how much of the players' whole picture its view has, by height: two players' have a half each. What
                                        // goes by the picture's height goes by the whole one's, and they see what a single player does
    friend bool operator==(const Camera &, const Camera &) = default;
};

inline float fov_y_from_4_3(float across_4_3) { return 2.0f * std::atan(std::tan(across_4_3 * 0.5f) * 0.75f); }

inline core::Mat4 view_matrix(const Camera &c)
{
    using namespace core;
    const Vec3 f = normalize(c.forward), r = normalize(cross(f, c.up)), d = cross(f, r);
    return {{r.x, d.x, f.x, 0}, {r.y, d.y, f.y, 0}, {r.z, d.z, f.z, 0}, {-dot(r, c.position), -dot(d, c.position), -dot(f, c.position), 1}};
}

inline core::Mat4 projection_matrix(const Camera &c, float aspect)      // aspect: width over height
{
    const float y = 1.0f / std::tan(c.fov_y * 0.5f), n = c.near_distance, f = c.far_distance;
    return {{y / aspect, 0, 0, 0}, {0, y, 0, 0}, {0, 0, -n / (f - n), 1}, {0, 0, f * n / (f - n), 0}};
}

inline core::Mat4 world_to_clip(const Camera &c, float aspect) { return projection_matrix(c, aspect) * view_matrix(c); }

// The distance ahead of the camera (along forward) of a depth as projection_matrix writes it.
inline float distance_of_depth(const Camera &c, float depth)
{
    const float n = c.near_distance, f = c.far_distance;
    return f * n / (depth * (f - n) + n);
}

// How big a ball looks: its radius as a part of half the players' whole picture's height. The game's rule for LODs: the distance is to the ball's near
// side; right beside the camera it is the largest there is, behind the camera 0.
inline float seen_size(const Camera &c, core::Vec3 center, float radius)
{
    const core::Vec3 to = center - c.position;
    if (core::dot(to, core::normalize(c.forward)) < -radius) return 0.0f;
    const float away = core::length(to) - radius, zoom = c.share / std::tan(c.fov_y * 0.5f);
    return radius < away ? radius * zoom / away : zoom;
}

// How soft what lies at 1 / one_over_ahead metres is, 0..1.
inline float softness(const Camera &c, float one_over_ahead)
{
    return c.focus_fade > 0 ? std::clamp(std::max(one_over_ahead - c.focus_near, c.focus_far - one_over_ahead) / c.focus_fade, 0.0f, 1.0f) : 0.0f;
}

// Between two world steps. At a cut the caller uses the later one.
inline Camera between(const Camera &a, const Camera &b, float t)
{
    using namespace core;
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    Camera c;
    c.position = lerp(a.position, b.position, t);
    c.forward = normalize(lerp(a.forward, b.forward, t));
    c.up = normalize(lerp(a.up, b.up, t));
    c.fov_y = lerp(a.fov_y, b.fov_y, t);
    c.near_distance = lerp(a.near_distance, b.near_distance, t);
    c.far_distance = lerp(a.far_distance, b.far_distance, t);
    const Camera &from = a.focus_fade > 0 ? a : b;      // a focus comes and goes at once
    c.focus_near = lerp(from.focus_near, b.focus_near, t);
    c.focus_far = lerp(from.focus_far, b.focus_far, t);
    c.focus_fade = b.focus_fade > 0 ? lerp(from.focus_fade, b.focus_fade, t) : 0.0f;
    c.share = b.share;
    return c;
}

} // namespace world
