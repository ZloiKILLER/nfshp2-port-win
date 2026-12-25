#include "app/car_shade.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace app {

using core::Vec2;
using core::Vec3;

namespace {

constexpr float kBelow = 0.6f, kAbove = 0.25f;          // metres the box reaches past the ground
constexpr float kLeastSide = 0.2f;                      // of a car's own direction, seen from above

struct Ground {                                         // z = height + slope . (place - middle)
    Vec2 middle, slope;
    float height = 0;
    float at(Vec2 p) const { return height + core::dot(slope, p - middle); }
};

// The plane of most of the corners: worked out over and over, each time with less of what lies off it.
Ground ground_of(std::span<const Vec3> corners)
{
    std::vector<float> heights;
    Vec2 middle;
    const float each = 1 / static_cast<float>(corners.size());
    for (const Vec3 c : corners) heights.push_back(c.z), middle = middle + Vec2{c.x, c.y} * each;
    std::nth_element(heights.begin(), heights.begin() + static_cast<std::ptrdiff_t>(heights.size() / 2), heights.end());
    Ground g{middle, {}, heights[heights.size() / 2]};
    for (float off = 2; off > 0.1f; off *= 0.6f) {
        float w = 0, xx = 0, xy = 0, yy = 0, xz = 0, yz = 0, z = 0;
        Vec2 about;
        const auto part = [&](Vec3 c) {
            const float d = (c.z - g.at({c.x, c.y})) / off;
            return 1 / ((1 + d * d) * (1 + d * d));
        };
        for (const Vec3 c : corners) {
            const float p = part(c);
            w += p, about = about + (Vec2{c.x, c.y} - middle) * p, z += (c.z - g.height) * p;
        }
        about = about * (1 / w), z /= w;
        for (const Vec3 c : corners) {
            const float p = part(c);
            const Vec2 d = Vec2{c.x, c.y} - middle - about;
            const float up = c.z - g.height - z;
            xx += p * d.x * d.x, xy += p * d.x * d.y, yy += p * d.y * d.y, xz += p * d.x * up, yz += p * d.y * up;
        }
        const float whole = xx * yy - xy * xy;
        if (whole < 1e-4f * (xx + yy) * (xx + yy)) break;                                       // they lie on a line
        const Vec2 slope{(xz * yy - yz * xy) / whole, (yz * xx - xz * xy) / whole};
        g.height += z - core::dot(slope, about);
        g.slope = slope;
    }
    return g;
}

} // namespace

std::optional<LaidShade> lay_shade(const core::Affine &car, std::span<const Vec3> corners)
{
    const Vec2 ahead{car.x.x, car.x.y}, aside{car.y.x, car.y.y};
    if (corners.size() < 3 || core::length(ahead) < kLeastSide || core::length(aside) < kLeastSide) return {};
    const Ground ground = ground_of(corners);
    LaidShade laid;
    laid.place.z = core::normalize(Vec3{-ground.slope.x, -ground.slope.y, 1});
    laid.place.x = core::normalize(Vec3{ahead.x, ahead.y, core::dot(ground.slope, ahead)});
    laid.place.y = core::cross(laid.place.z, laid.place.x);
    laid.place.origin = {car.origin.x, car.origin.y, ground.at({car.origin.x, car.origin.y})};
    for (const Vec3 c : corners) {
        const Vec3 d = Vec3{c.x, c.y, ground.at({c.x, c.y})} - laid.place.origin;
        laid.box.add({core::dot(d, laid.place.x), core::dot(d, laid.place.y), 0});
    }
    laid.box.low.z = -kBelow, laid.box.high.z = kAbove;
    return laid;
}

} // namespace app
