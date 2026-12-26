#include "core/testing.h"
#include "world/camera.h"
#include "world/environment.h"
#include "world/instance.h"

using core::testing::near;

int main()
{
    using namespace core;
    world::Camera camera;                               // at the origin, looking along x: left is +y
    camera.near_distance = 0.5f;
    camera.far_distance = 1000;
    const Mat4 clip = world::world_to_clip(camera, 2.0f);
    auto on_screen = [&](Vec3 p) {
        const Vec4 c = clip * vec4(p, 1);
        return Vec3{c.x / c.w, c.y / c.w, c.z / c.w};
    };
    CHECK(near(on_screen({10, 0, 0}).x, 0) && near(on_screen({10, 0, 0}).y, 0));
    CHECK(on_screen({10, 1, 0}).x < 0);                 // to the left
    CHECK(on_screen({10, 0, 1}).y < 0);                 // up
    CHECK(near(on_screen({0.5f, 0, 0}).z, 1) && near(on_screen({1000, 0, 0}).z, 0));
    for (float d : {0.6f, 5.0f, 400.0f}) CHECK(near(world::distance_of_depth(camera, on_screen({d, 0, 0}).z), d, d * 1e-3));

    // the top edge of the picture is half the angle up; twice as wide as high
    const float t = std::tan(camera.fov_y / 2);
    CHECK(near(on_screen({10, 0, 10 * t}).y, -1) && near(on_screen({10, -10 * t * 2, 0}).x, 1));

    // a triangle facing the camera, counter-clockwise from its front, stays so for Vulkan (which wants a negative area with y down)
    const Vec3 a = on_screen({10, 1, 0}), b = on_screen({10, -1, 0}), c = on_screen({10, 0, 1});
    CHECK(dot(cross(Vec3{0, -2, 0}, Vec3{0, -1, 1}), Vec3{-1, 0, 0}) > 0);
    CHECK((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) < 0);

    const Frustum f = frustum_of(clip);
    CHECK(overlap(f, {{9, -1, -1}, {11, 1, 1}}) == Overlap::inside);
    CHECK(overlap(f, {{-11, -1, -1}, {-9, 1, 1}}) == Overlap::outside);
    CHECK(overlap(f, {{990, -1, -1}, {1010, 1, 1}}) == Overlap::partly);
    CHECK(overlap(f, {{1010, -1, -1}, {1020, 1, 1}}) == Overlap::outside);

    // 90 degrees across 4:3: a ball of radius 3 seen from 103 metres has 3 / 100 of half the width, 4 / 100 of half the height
    camera.fov_y = world::fov_y_from_4_3(kPi / 2);
    CHECK(near(world::seen_size(camera, {103, 0, 0}, 3), 0.04, 1e-5));
    CHECK(world::seen_size(camera, {-103, 0, 0}, 3) == 0 && world::seen_size(camera, {1, 0, 0}, 3) > 1);
    // the same lens over half the height, one of two players': the ball is as large on the screen, and counts as large
    world::Camera of_two = camera;
    of_two.fov_y = 2 * std::atan(std::tan(camera.fov_y / 2) * 0.5f), of_two.share = 0.5f;
    CHECK(near(world::seen_size(of_two, {103, 0, 0}, 3), 0.04, 1e-5) && world::between(camera, of_two, 0.5f).share == 0.5f);

    const world::Fog fog{{0.5f, 0.5f, 0.5f}, 0.8f, 10, 200, 1.5f};
    CHECK(world::fog_cover(fog, 5) == 0 && near(world::fog_cover(fog, 200), 0.8) && near(world::fog_cover(fog, 900), 0.8));
    CHECK(world::fog_cover(fog, 20) < world::fog_cover(fog, 40));

    world::InstanceFlags flags = world::InstanceFlag::car | world::InstanceFlag::no_ao;
    CHECK(flags.has(world::InstanceFlag::car) && !flags.has(world::InstanceFlag::casts_shadow));
    return core::testing::failures("world");
}
