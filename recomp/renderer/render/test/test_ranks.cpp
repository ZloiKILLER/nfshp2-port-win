// Two walls in one plane, cut into triangles in different ways: whichever has the higher rank is seen, whole, however the camera trembles.
#include <array>
#include <cmath>

#include "core/log.h"
#include "picture_tools.h"
#include "render/diagnostics.h"
#include "test_pictures.h"

namespace {

constexpr core::Vec3 kEye{-2113.37f, 1741.93f, 63.21f};             // as far from the middle of the world as a track's things are

// Walls of 2 x 2 metres that face -x, each of so many strips: a red one, a green one.
world::AssetLibrary walls()
{
    world::AssetLibrary own;
    own.name = "walls";
    for (const auto &[strips, colour] : {std::pair{1, core::Vec4{1, 0, 0, 1}}, std::pair{7, core::Vec4{0, 1, 0, 1}}}) {
        world::Material m;
        m.name = "wall";
        own.materials.push_back(m);
        world::Mesh mesh;
        for (int i = 0; i <= strips; ++i)
            for (const float z : {-1.0f, 1.0f}) mesh.vertices.push_back({{0, 1 - 2 * static_cast<float>(i) / static_cast<float>(strips), z}, {-1, 0, 0}, colour, {}});
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(strips); ++i)
            for (const std::uint32_t k : {0u, 2u, 1u, 1u, 2u, 3u}) mesh.indices.push_back(i * 2 + k);
        world::Submesh s;
        s.material = world::MaterialId{static_cast<std::uint32_t>(own.materials.size() - 1)};
        s.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size()), s.index_count = static_cast<std::uint32_t>(mesh.indices.size());
        for (const world::Vertex &v : mesh.vertices) s.bounds.add(v.position);
        mesh.bounds = s.bounds;
        mesh.submeshes.push_back(s);
        own.meshes.push_back(mesh);
        world::Model model;
        model.bounds = mesh.bounds, model.radius = 1.5f;
        model.lods.push_back({world::MeshId{static_cast<std::uint32_t>(own.meshes.size() - 1)}, world::kSmallestDrawn, false});
        own.models.push_back(model);
    }
    return own;
}

struct Seen {
    std::size_t red = 0, green = 0, other = 0;
};

} // namespace

void test_ranks(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    for (const render::CullOn on : {render::CullOn::card, render::CullOn::processor}) {
        render::diagnostics().cull_on = on;
        auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
        render::diagnostics() = {};
        CHECK(made.ok());
        if (!made) return;
        render::Renderer &r = **made;
        render::RenderSettings plain;
        plain.ambient_occlusion = render::Quality::off, plain.antialiasing = render::Antialiasing::off;
        r.set_settings(plain);
        generated::Loaded loaded;
        const auto library = r.add_library(walls());
        CHECK(generated::load(r, town, loaded) && library.ok());
        if (!library) return;

        // the two at a distance, as large as half the picture's height; the green one a little turned in its plane and moved by some of its points
        const auto look = [&](float away, const world::SurfaceRanks &ranks) {
            std::array<world::Instance, 2> both;
            const float size = away * 0.25f;
            for (std::size_t i = 0; i < 2; ++i) {
                both[i].id = i + 1;
                both[i].library = *library;
                both[i].model = world::ModelId{static_cast<std::uint32_t>(i)};
                both[i].current = core::translation(kEye + core::Vec3{away, 0, 0}) * core::rotation_x(i == 0 ? 0.0f : 0.2f);
                both[i].current.y = both[i].current.y * size, both[i].current.z = both[i].current.z * size;
                both[i].previous = both[i].current;
            }
            const auto scenery = r.add_scenery(*library, both, ranks);
            CHECK(scenery.ok());
            Seen seen;
            if (!scenery) return seen;
            for (int k = 0; k < 6; ++k) {
                render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
                f.scenery = *scenery;
                for (render::View &v : f.views) {
                    v.instances.clear();
                    v.scenery = {{0, 0}, {1, 0}};
                    v.current.position = kEye + core::Vec3{0.00013f, -0.00031f, 0.00023f} * static_cast<float>(k);
                    v.current.forward = core::normalize({1, 0.21f + 0.00007f * static_cast<float>(k), 0.13f});
                    v.previous = v.current;
                }
                CHECK(r.submit(f).ok());
                const core::Image p = card.picture(r, nullptr, 3);
                if (p.rgba.empty()) return seen;
                // where both of them are for certain: about the middle of the wall
                const world::Camera &c = f.views.front().current;
                const core::Vec3 ahead = core::normalize(c.forward), right = core::normalize(core::cross(ahead, {0, 0, 1})), down = core::cross(ahead, right), way{1, 0, 0};
                const float scale = kHeight / 2.0f / std::tan(c.fov_y / 2), depth = core::dot(way, ahead);
                const int x = static_cast<int>(kWidth / 2.0f + core::dot(way, right) / depth * scale), y = static_cast<int>(kHeight / 2.0f + core::dot(way, down) / depth * scale);
                for (int dy = -60; dy <= 60; ++dy)
                    for (int dx = -60; dx <= 60; ++dx) {
                        const core::Vec3 colour = colour_at(p, x + dx, y + dy);
                        ++(colour.x > 200 && colour.y < 50 ? seen.red : colour.y > 200 && colour.x < 50 ? seen.green : seen.other);
                    }
            }
            r.remove_scenery(*scenery);
            return seen;
        };
        const auto ranks = [](int red, int green) { return world::SurfaceRanks{{0, 1}, {static_cast<std::uint8_t>(red), static_cast<std::uint8_t>(green)}}; };
        std::size_t fights = 0;
        for (const float away : {2.5f, 8.0f, 40.0f, 300.0f, 900.0f}) {
            const Seen none = look(away, {}), green = look(away, ranks(0, 1)), red = look(away, ranks(1, 0)), high = look(away, ranks(14, 15));
            fights += std::min(none.red, none.green);
            const bool whole = green.red + green.other == 0 && red.green + red.other == 0 && high.red + high.other == 0;
            if (!CHECK(whole))
                std::printf("  %s, %s, %.1f m: no ranks %zu red %zu green %zu other; green on top %zu %zu %zu; red on top %zu %zu %zu; of 14 and 15 %zu %zu %zu\n", info.called().c_str(),
                            on == render::CullOn::card ? "culled on the card" : "on the processor", static_cast<double>(away), none.red, none.green, none.other, green.red, green.green, green.other,
                            red.red, red.green, red.other, high.red, high.green, high.other);
        }
        CHECK(fights > 100);                            // without ranks they do fight: else this test sees nothing
    }
    CHECK(core::logged_errors() == errors);
}
