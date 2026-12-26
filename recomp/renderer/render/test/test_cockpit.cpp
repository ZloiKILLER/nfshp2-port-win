// The view from behind the wheel: the light on a dashboard that is stretched to its place, the windscreen over the street, and the first
// pictures of a view the player has just changed to.
#include <array>
#include <cmath>
#include <optional>

#include "core/log.h"
#include "picture_tools.h"
#include "test_pictures.h"

namespace {

using core::Affine;
using core::Vec3;

constexpr Vec3 kStretch{0.9f, 1.7f, 1.7f};              // the game's own of a dashboard
constexpr std::array<Vec3, 5> kFacing{{{-1, 0, 0}, {-0.6f, 0, 0.8f}, {0, 0, 1}, {-0.6f, 0.64f, 0.48f}, {-0.6f, -0.64f, 0.48f}}};
constexpr float kLit = 0.8f;
constexpr int kStripRows = 8;                           // of 64: the dark strip along the windscreen's top
enum Model : std::uint32_t { dash, windscreen };

Vec3 middle_of_part(std::size_t i) { return {0, 0.12f * (2 - static_cast<float>(i)), -0.05f}; }

// A dashboard of five squares, each facing its own way, and a windscreen as the game's: a dark strip above, a light shade below.
world::AssetLibrary own_library()
{
    world::AssetLibrary own;
    own.name = "cockpit";
    world::Texture t;
    t.name = "windscreen", t.width = t.height = 64, t.levels = 1, t.alpha = world::AlphaKind::smooth;
    t.wrap_u = t.wrap_v = world::Wrap::clamp;
    for (int i = 0; i < 64 * 64; ++i)
        for (const int v : i / 64 < kStripRows ? std::array{0, 0, 0, 146} : std::array{32, 32, 32, 46}) t.rgba.push_back(static_cast<std::uint8_t>(v));
    own.textures.push_back(std::move(t));
    auto add = [&](const char *name, const world::Material &m, const std::vector<world::Vertex> &vertices) {
        own.materials.push_back(m);
        own.materials.back().name = name;
        world::Mesh mesh;
        mesh.name = name;
        mesh.vertices = vertices;
        world::Submesh s;
        s.material = world::MaterialId{static_cast<std::uint32_t>(own.materials.size() - 1)};
        for (std::uint32_t i = 0; i < vertices.size(); i += 4)
            for (const std::uint32_t k : {0u, 1u, 2u, 2u, 1u, 3u}) mesh.indices.push_back(i + k);
        for (const world::Vertex &v : vertices) s.bounds.add(v.position);
        s.vertex_count = static_cast<std::uint32_t>(vertices.size()), s.index_count = static_cast<std::uint32_t>(mesh.indices.size());
        mesh.bounds = s.bounds;
        mesh.submeshes.push_back(s);
        own.meshes.push_back(mesh);
        world::Model model;
        model.name = name, model.bounds = mesh.bounds, model.radius = 2;
        model.lods.push_back({world::MeshId{static_cast<std::uint32_t>(own.meshes.size() - 1)}, world::kSmallestDrawn, false});
        own.models.push_back(model);
    };
    std::vector<world::Vertex> vertices;
    for (std::size_t i = 0; i < kFacing.size(); ++i)
        for (const auto &[y, z] : {std::pair{1.0f, -1.0f}, {-1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}})
            vertices.push_back({middle_of_part(i) + Vec3{0, y * 0.05f, z * 0.03f}, kFacing[i], {1, 1, 1, 1}, {}});
    world::Material m;
    m.kind = world::MaterialClass::lit;
    m.writes_depth = true;
    add("dash", m, vertices);
    vertices.clear();
    for (const auto &[y, z] : {std::pair{1.0f, -1.0f}, {-1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}})
        vertices.push_back({{0, y, z}, {}, {1.5f, 1.5f, 1.5f, 1}, {(1 - y) / 2, (1 - z) / 2}});
    m.kind = world::MaterialClass::blend_lerp;
    m.texture = world::TextureId{0};
    m.writes_depth = false, m.sorted = false, m.order = 5;
    add("windscreen", m, vertices);
    return own;
}

struct Seat {
    Card card;
    std::unique_ptr<render::Renderer> renderer;
    generated::Loaded loaded;
    world::LibraryId own;

    Seat(const CardOf &info, core::JobPool &jobs, const generated::Town &town) : card(info)
    {
        auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
        CHECK(made.ok());
        if (!made) return;
        const auto library = (*made)->add_library(own_library());
        if (!CHECK(generated::load(**made, town, loaded) && library.ok())) return;
        own = *library;
        renderer = std::move(*made);
    }
    void put(render::Frame &f, Model what, const Affine &at, std::uint32_t light = world::kNone) const
    {
        world::Instance i;
        i.id = i.owner = 900 + f.instances.size();
        i.library = own, i.model = world::ModelId{what};
        i.previous = i.current = at;
        i.flags = world::InstanceFlags(world::InstanceFlag::car) | world::InstanceFlag::no_ao | world::InstanceFlag::cockpit;
        i.light = light;
        f.views.back().instances.push_back({static_cast<std::uint32_t>(f.instances.size()), 0});
        f.instances.push_back(i);
    }
    core::Image shown(const render::Frame &f, const char *name = nullptr)
    {
        CHECK(renderer->submit(f).ok());
        return card.picture(*renderer, name);
    }
    core::Image between_steps(const render::Frame &f, float fraction)
    {
        CHECK(renderer->submit(f).ok());
        for (int i = 0; i < 3; ++i) CHECK(renderer->draw(fraction) == render::DrawResult::drawn);
        auto p = renderer->read_picture();
        CHECK(p.ok());
        return p ? std::move(*p) : core::Image{};
    }
};

// Where in the picture a place of the world is.
std::array<int, 2> pixel_of(const world::Camera &c, Vec3 p)
{
    const Vec3 a = core::normalize(c.forward), r = core::normalize(core::cross(a, c.up)), d = core::cross(a, r), v = p - c.position;
    const float high = std::tan(c.fov_y / 2) * core::dot(v, a), wide = high * kWidth / kHeight;
    return {static_cast<int>((core::dot(v, r) / wide + 1) * 0.5f * kWidth), static_cast<int>((core::dot(v, d) / high + 1) * 0.5f * kHeight)};
}

constexpr generated::Choice kStreet{.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false};

// The game lights a thing in the thing's own space, before it is stretched: by the angle between its normals and the light turned back.
void light_on_a_stretched_dash(Seat &s, const std::string &called, const generated::Town &town)
{
    render::Frame f = generated::frame_at(s.loaded, town, 1, kWidth, kHeight, kStreet);
    f.views.back().scenery.clear(), f.views.back().instances.clear();
    world::Camera &eye = f.views.back().current;
    eye.forward = {1, 0, 0}, eye.up = {0, 0, 1};
    f.views.back().previous = eye;
    const Affine turned = core::rotation_z(0.25f) * core::rotation_y(-0.15f);
    Affine at = turned * Affine{{kStretch.x, 0, 0}, {0, kStretch.y, 0}, {0, 0, kStretch.z}, {}};
    at.origin = eye.position + Vec3{0.9f, 0, 0};
    const Vec3 light = core::normalize(Vec3{-0.5f, 0.3f, 0.7f});        // in the dashboard's own space
    world::LightRig rig;
    rig.lights[0] = {turned.direction(light), {kLit, kLit, kLit}};
    f.light_rigs.push_back(rig);
    s.put(f, dash, at, static_cast<std::uint32_t>(f.light_rigs.size() - 1));
    const core::Image p = s.shown(f, "stretched_dash");
    if (p.rgba.empty()) return;
    std::printf("%s: light on a stretched dashboard, of 255:", called.c_str());
    for (std::size_t i = 0; i < kFacing.size(); ++i) {
        const auto [x, y] = pixel_of(eye, at.point(middle_of_part(i)));
        const float wanted = 255 * kLit * std::max(core::dot(kFacing[i], light), 0.0f), got = colour_at(p, x, y).x;
        std::printf(" %.0f (%.0f)", got, wanted);
        CHECK(core::testing::near(got, wanted, 2.5));
    }
    std::printf("\n");
}

// The windscreen lies over the street, nearer than the street's own nearest place, and behind the dashboard.
void windscreen_over_the_street(Seat &s, const std::string &called, const generated::Town &town)
{
    render::RenderSettings plain;                       // a smoothed edge is another one under the windscreen
    plain.antialiasing = render::Antialiasing::off;
    s.renderer->set_settings(plain);
    render::Frame f = generated::frame_at(s.loaded, town, 1, kWidth, kHeight, kStreet);
    const world::Camera eye = f.views.back().current;
    const Vec3 a = core::normalize(eye.forward), left = core::normalize(core::cross(eye.up, a)), up = core::cross(a, left);
    world::LightRig rig;
    rig.ambient = {0.8f, 0, 0.8f};                      // nothing in the street has that colour
    f.light_rigs.push_back(rig);
    s.put(f, dash, {a, left, up, eye.position + a * 0.25f}, static_cast<std::uint32_t>(f.light_rigs.size() - 1));
    const core::Image bare = s.shown(f);
    constexpr float kAway = 0.3f, kHigh = 0.1f;         // it leaves the picture's edges free
    s.put(f, windscreen, {a, left * (2 * kHigh), up * kHigh, eye.position + a * kAway});
    const core::Image p = s.shown(f, "windscreen");
    if (p.rgba.empty() || bare.rgba.empty()) return;
    const float half = kHigh / kAway / std::tan(eye.fov_y / 2) * kHeight / 2;
    const int top = static_cast<int>(kHeight / 2 - half), bottom = static_cast<int>(kHeight / 2 + half), strip = top + static_cast<int>(half * 2 * kStripRows / 64);
    std::size_t looked[4]{}, wrong[4]{};                // outside, the strip, the shade, the dashboard before it
    for (int y = 4; y < kHeight; y += 3)
        for (int x = 4; x < kWidth; x += 3) {
            const bool within = std::abs(x - kWidth / 2) < half * 2 - 4 && y > top + 4 && y < bottom - 4;
            const bool outside = std::abs(x - kWidth / 2) > half * 2 + 4 || y < top - 4 || y > bottom + 4;
            if ((!within && !outside) || (within && std::abs(y - strip) < 8)) continue;
            const Vec3 was = colour_at(bare, x, y), is = colour_at(p, x, y);
            const bool on_dash = core::length(was - Vec3{204, 0, 204}) < 3;
            const std::size_t kind = outside ? 0 : on_dash ? 3 : y < strip ? 1 : 2;
            const float share = kind == 1 ? 146 / 255.0f : kind == 2 ? 46 / 255.0f : 0, colour = kind == 2 ? 48.0f : 0;
            const Vec3 off = was * (1 - share) + Vec3{colour, colour, colour} * share - is;
            ++looked[kind];
            wrong[kind] += std::max({std::abs(off.x), std::abs(off.y), std::abs(off.z)}) > 2.5f;
        }
    std::printf("%s: the windscreen, wrong of the places looked at: %zu of %zu in the dark strip, %zu of %zu in the shade, %zu of %zu on the dashboard, %zu of %zu beside it\n",
                called.c_str(), wrong[1], looked[1], wrong[2], looked[2], wrong[3], looked[3], wrong[0], looked[0]);
    for (std::size_t i = 0; i < 4; ++i) CHECK(looked[i] > 500 && wrong[i] == 0);
}

// In the step in which a view changes there is nothing to go on from: all of its pictures are of the new moment, the cars with the eye.
void first_pictures_of_a_view(Seat &s, const std::string &called, const generated::Town &town)
{
    render::Frame f = generated::frame_at(s.loaded, town, 1, kWidth, kHeight, {.mirror = false, .surroundings = false, .effects = false, .hud = false});
    std::size_t differ[2]{};
    for (const bool cut : {false, true}) {
        f.views.back().cut = cut;
        differ[cut] = compare(s.between_steps(f, 0), s.between_steps(f, 1)).pixels;
    }
    std::printf("%s: a step's first picture and its last: %zu pixels differ, %zu when the view has just changed\n", called.c_str(), differ[0], differ[1]);
    CHECK(differ[0] > 5000 && differ[1] == 0);
}

} // namespace

void test_cockpit(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Seat s(info, jobs, town);
    if (!s.renderer) return;
    light_on_a_stretched_dash(s, info.called(), town);
    windscreen_over_the_street(s, info.called(), town);
    first_pictures_of_a_view(s, info.called(), town);
    CHECK(core::logged_errors() == errors);
}
