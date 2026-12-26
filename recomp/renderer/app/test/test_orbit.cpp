// Photo Mode's camera on its ring: over a flat road, beside a slope, in a tunnel, behind a low wall, and how it comes back.
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

#include "app/orbit_guard.h"
#include "app/test/parts.h"
#include "core/testing.h"

using app::Orbit;
using app::OrbitGuard;
using core::kDegree;
using core::Vec3;
using core::testing::near;

namespace {

// A track of squares, each a mesh of its own.
struct Land {
    world::TrackScene scene;

    Land()
    {
        scene.assets.materials.resize(2);
        scene.assets.materials[1].kind = world::MaterialClass::blend_lerp;
        scene.sections.emplace_back();
        square({{{-40, -4, 0}, {40, -4, 0}, {40, 4, 0}, {-40, 4, 0}}});         // a road along x, 8 m wide
    }
    // counter-clockwise from its front
    void square(const std::array<Vec3, 4> &corner, bool in_place = true, std::uint32_t material = 0)
    {
        const std::uint32_t n = static_cast<std::uint32_t>(scene.assets.meshes.size());
        world::Mesh mesh;
        for (const Vec3 p : corner) mesh.vertices.push_back({.position = p, .normal = {}, .uv = {}});
        mesh.indices = {0, 1, 2, 0, 2, 3};
        mesh.submeshes.push_back({.index_count = 6, .vertex_count = 4, .material = world::MaterialId{material}, .bounds = {}, .cone = {}});
        scene.assets.meshes.push_back(mesh);
        world::Model model;
        model.lods = {{world::MeshId{n}, 0}};
        scene.assets.models.push_back(model);
        world::Instance instance;
        instance.model = world::ModelId{n};
        scene.instances.push_back(instance);
        scene.in_place.push_back(in_place);
        scene.sections[0].instance_count = n + 1;
    }
    OrbitGuard guard(const core::Affine &car = {}) const
    {
        OrbitGuard g;
        g.stand(app::SeenGround(scene), car);
        return g;
    }
};

constexpr float kLow = OrbitGuard::kLowest;

float height(const Orbit &o) { return o.radius * std::sin(o.tilt); }

void test_flat()
{
    OrbitGuard g = Land().guard();
    CHECK(g.faces() == 2);
    const Orbit far_off{0, kLow, 9}, usual{0.7f, 20 * kDegree, 5};
    CHECK(g.keep(far_off, false, false) == far_off);    // a low shot from far off stays as it is
    g.forget();
    CHECK(g.keep(usual, false, false) == usual);
    g.forget();
    const Orbit close = g.keep({0, kLow, 3}, false, false);            // near by the picture's edge was in the asphalt
    CHECK(close.radius == 3 && close.tilt > kLow && close.tilt < 4.2f * kDegree && height(close) > 0.17f && height(close) < 0.22f);
    const float steps = close.tilt / OrbitGuard::kAngleStep;
    CHECK(near(steps, std::round(steps), 1e-2));
    CHECK(g.keep(close, false, false) == close);        // and nothing moves by itself
}

void test_slope()
{
    Land land;                                          // up from the road's left edge, 30 degrees
    land.square({{{-40, 4, 0}, {40, 4, 0}, {40, 24, 11.5f}, {-40, 24, 11.5f}}});
    OrbitGuard g = land.guard();
    Orbit at = g.keep({0, kLow, 9}, false, false);
    CHECK(near(at.tilt, kLow, 1e-5) && at.radius == 9);
    float most = 0, largest = 0;
    for (int i = 1; i <= 180; ++i) {                    // all the way over the slope
        const Orbit next = g.keep({static_cast<float>(i) * kDegree, at.tilt, at.radius}, false, false);
        CHECK(g.clear(next));
        const Vec3 eye = core::rotation_z(next.turn).point({next.radius * std::cos(next.tilt), 0, height(next)});
        CHECK(eye.y < 4 || eye.z > (eye.y - 4) * 0.575f);
        most = std::max(most, height(next)), largest = std::max({largest, std::abs(next.tilt - at.tilt) * next.radius, std::abs(next.radius - at.radius)});
        at = next;
    }
    CHECK(most > 1 && largest < 0.6f);                  // it went over it, without a leap
    CHECK(near(at.tilt, kLow, 1e-4) && near(at.radius, 9, 1e-3));      // and down again behind it
    // held up by the slope and moved up by hand: at once, and there it stays
    g.forget();
    at = g.keep({90 * kDegree, kLow, 9}, false, false);
    CHECK(at.tilt > kLow || at.radius < 9);
    const Orbit higher = g.keep({at.turn, at.tilt + 0.1f, at.radius}, true, false);
    CHECK(near(higher.tilt, at.tilt + 0.1f, 1e-3) || higher.tilt > at.tilt);
    // down into it by hand: it slides over it
    Orbit down = higher;
    for (int i = 0; i < 40; ++i) down = g.keep({down.turn, down.tilt - 0.02f, down.radius}, true, false), CHECK(g.clear(down));
}

void test_tunnel()
{
    Land land;                                          // walls and a ceiling, met from inside; the mountain over it
    land.square({{{-40, 4, 0}, {40, 4, 0}, {40, 4, 5}, {-40, 4, 5}}});
    land.square({{{40, -4, 0}, {-40, -4, 0}, {-40, -4, 5}, {40, -4, 5}}});
    land.square({{{-40, 4, 5}, {40, 4, 5}, {40, -4, 5}, {-40, -4, 5}}});
    land.square({{{-60, -60, 8}, {60, -60, 8}, {60, 60, 8}, {-60, 60, 8}}});
    OrbitGuard g = land.guard();
    CHECK(!g.clear({90 * kDegree, kLow, 9}));
    CHECK(!g.clear({0, 80 * kDegree, 9}));              // over the ceiling, whatever is up there
    CHECK(g.clear({0, 10 * kDegree, 9}));
    Orbit at = g.keep({0, 10 * kDegree, 9}, false, false);
    for (int i = 1; i <= 360; ++i) {
        at = g.keep({static_cast<float>(i) * kDegree, at.tilt, at.radius}, false, false);
        CHECK(g.clear(at));
        const Vec3 eye = core::rotation_z(at.turn).point({at.radius * std::cos(at.tilt), 0, height(at)});
        CHECK(std::abs(eye.y) < 4 && eye.z < 5);
    }
    CHECK(near(at.tilt, 10 * kDegree, 1e-3) && near(at.radius, 9, 1e-3));
}

void test_what_is_no_ground()
{
    Land land;
    land.square({{{-40, 4, 0}, {40, 4, 0}, {40, 30, 0}, {-40, 30, 0}}});                    // grass
    const Orbit low{90 * kDegree, 4 * kDegree, 7};
    CHECK(land.guard().clear(low));
    land.square({{{-40, 5, 0}, {40, 5, 0}, {40, 5, 0.9f}, {-40, 5, 0.9f}}});                // a low wall along the road, and grass behind it
    CHECK(land.guard().clear(low));
    land.square({{{40, 5.5f, 0}, {-40, 5.5f, 0}, {-40, 5.5f, 9}, {40, 5.5f, 9}}}, false);   // a house put there
    land.square({{{-40, 4, 3}, {40, 4, 3}, {40, 30, 3}, {-40, 30, 3}}}, true, 1);           // what one sees through
    CHECK(land.guard().clear(low));
    // a car on a hill of 20 degrees: the ring goes with it
    Land hill;
    const core::Affine leans = core::rotation_y(-20 * kDegree);
    hill.scene.instances[0].current = leans;
    CHECK(hill.guard(leans).clear({0, kLow, 9}) && hill.guard(leans).clear({core::kPi, kLow, 9}) && !hill.guard().clear({0, kLow, 9}));
    OrbitGuard nothing;                                 // no track: as asked
    CHECK((nothing.keep({1, kLow, 3}, false, false) == Orbit{1, kLow, 3}));
}

// Two kerbs half a metre to the sides of the camera, 60 cm high: a picture of 16:9 goes between them, one of 32:9 would cut into both.
void test_wide_screen()
{
    Land land;
    land.square({{{-40, 0.5f, 0}, {40, 0.5f, 0}, {40, 0.5f, 0.6f}, {-40, 0.5f, 0.6f}}});
    land.square({{{40, -0.5f, 0}, {-40, -0.5f, 0}, {-40, -0.5f, 0.6f}, {40, -0.5f, 0.6f}}});
    OrbitGuard g = land.guard();
    const Orbit low{0, kLow, 9};
    const auto kept = [&](float wide) {
        g.screen(wide);
        g.forget();
        return g.keep(low, false, false);
    };
    CHECK(kept(4.0f / 3) == low && kept(16.0f / 9) == low && kept(21.0f / 9) == low);
    const Orbit over = kept(32.0f / 9);
    std::printf("orbit: over two kerbs of 0.6 m at %.3f m on a screen of 32:9\n", height(over));
    CHECK(over.radius == 9 && near(height(over), 0.824f, 0.005));                       // the picture's lower edge just over them, as it looks down a little
    CHECK(kept(16.0f / 9) == low);
}

} // namespace

void test_orbit()
{
    test_flat();
    test_slope();
    test_tunnel();
    test_what_is_no_ground();
    test_wide_screen();
}
