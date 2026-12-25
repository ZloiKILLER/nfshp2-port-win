// Boxes, spheres, planes and the view's frustum.
#pragma once
#include <array>
#include <limits>

#include "core/math.h"

namespace core {

struct Aabb {
    Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec3 high{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};

    constexpr bool empty() const { return low.x > high.x || low.y > high.y || low.z > high.z; }
    constexpr void add(Vec3 p)
    {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    constexpr void join(const Aabb &b)
    {
        if (b.empty()) return;
        add(b.low);
        add(b.high);
    }
    constexpr Vec3 center() const { return (low + high) * 0.5f; }
    constexpr Vec3 half_size() const { return (high - low) * 0.5f; }
};

// The box around a box moved by a placement.
inline Aabb transformed(const Aabb &b, const Affine &a)
{
    if (b.empty()) return b;
    const Vec3 c = a.point(b.center()), h = b.half_size();
    const Vec3 r{std::abs(a.x.x) * h.x + std::abs(a.y.x) * h.y + std::abs(a.z.x) * h.z,
                 std::abs(a.x.y) * h.x + std::abs(a.y.y) * h.y + std::abs(a.z.y) * h.z,
                 std::abs(a.x.z) * h.x + std::abs(a.y.z) * h.y + std::abs(a.z.z) * h.z};
    return {c - r, c + r};
}

struct Sphere {
    Vec3 center;
    float radius = 0;
};

// dot(normal, p) + distance is above 0 on the inner side.
struct Plane {
    Vec3 normal;
    float distance = 0;
    constexpr float side(Vec3 p) const { return dot(normal, p) + distance; }
};

enum class Overlap { outside, partly, inside };

struct Frustum {
    std::array<Plane, 6> planes;        // left, right, top, bottom, near, far
};

// Of a world-to-clip matrix as world/camera.h makes it: x and y within -w..w, z within 0..w.
inline Frustum frustum_of(const Mat4 &m)
{
    const Vec4 rx{m.x.x, m.y.x, m.z.x, m.w.x}, ry{m.x.y, m.y.y, m.z.y, m.w.y};
    const Vec4 rz{m.x.z, m.y.z, m.z.z, m.w.z}, rw{m.x.w, m.y.w, m.z.w, m.w.w};
    auto plane = [](Vec4 r) {
        const float l = length(xyz(r));
        const float k = l > 0.0f ? 1.0f / l : 0.0f;
        return Plane{xyz(r) * k, r.w * k};
    };
    return {{plane(rw + rx), plane(rw - rx), plane(rw + ry), plane(rw - ry), plane(rw - rz), plane(rz)}};
}

inline Overlap overlap(const Frustum &f, const Aabb &b)
{
    const Vec3 c = b.center(), h = b.half_size();
    Overlap result = Overlap::inside;
    for (const Plane &p : f.planes) {
        const float r = std::abs(p.normal.x) * h.x + std::abs(p.normal.y) * h.y + std::abs(p.normal.z) * h.z;
        const float d = p.side(c);
        if (d < -r) return Overlap::outside;
        if (d < r) result = Overlap::partly;
    }
    return result;
}

} // namespace core
