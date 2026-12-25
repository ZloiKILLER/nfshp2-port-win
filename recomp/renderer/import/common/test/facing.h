// Do the triangles face where their cone says? What it is wrong about is left out of the picture when it is looked at from the front.
#pragma once
#include <algorithm>
#include <cmath>

#include "core/math.h"
#include "world/mesh.h"

struct Facing {
    int cones = 0, wrong = 0;           // cones that hide something; of these, with a triangle that faces another way

    // corner(i): the place of the i-th corner of so many, three a triangle.
    void add(const world::FacingCone &cone, std::size_t corners, auto corner)
    {
        if (!cone.can_cull()) return;
        ++cones;
        const float least = std::cos(std::min(cone.angle + 0.05f, core::kPi));
        for (std::size_t i = 0; i + 2 < corners; i += 3) {
            const core::Vec3 a = corner(i), n = core::cross(corner(i + 1) - a, corner(i + 2) - a);
            if (core::length(n) < 1e-6f || core::dot(core::normalize(n), cone.axis) >= least) continue;
            ++wrong;
            return;
        }
    }
};
