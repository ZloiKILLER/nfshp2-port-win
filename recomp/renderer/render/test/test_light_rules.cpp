// The game's rules of light on a picture, each on a scene made for it: how strong added light may be, what is cut out by its alpha, what
// fog lies over, what a lens leaves sharp, what belongs to one player's half alone.
#include <algorithm>
#include <array>
#include <bit>
#include <functional>
#include <optional>

#include "core/log.h"
#include "picture_tools.h"
#include "render/diagnostics.h"
#include "test_pictures.h"

namespace {

using core::Vec2;
using core::Vec3;
using core::Vec4;
using render::Rect;

constexpr float kCut = 0.375f;          // 48 of 128
constexpr Rect kLeft{{0, 0}, {0.5f, 1}}, kRight{{0.5f, 0}, {1, 1}};

// Pictures of its own: one red on its left and green on its right; one white whose alpha grows from left to right; one white; two gloss
// maps of a half, one on black and one on grey.
enum Own : std::uint32_t { two_colours, slope, white, black_gloss, grey_gloss };
// Models: a square of 2 metres that faces -x. The first two are see-through; then a road that shines, and what lies on a wet road to give it
// that shine, black and grey; then black paint that shows what is round it as bright as it is.
enum OwnModel : std::uint32_t { water, fall, shining_road, black_mask, grey_mask, mirror };
constexpr int kGrey = 100;

world::AssetLibrary own_library(bool water_writes_depth)
{
    world::AssetLibrary own;
    own.name = "rules of light";
    auto picture = [&](const char *name, world::AlphaKind alpha, auto colour) {
        world::Texture t;
        t.name = name, t.width = t.height = 64, t.levels = 1, t.alpha = alpha;
        t.wrap_u = t.wrap_v = world::Wrap::clamp;
        for (int i = 0; i < 64 * 64; ++i) {
            const std::array<int, 4> c = colour(i % 64);
            for (const int v : c) t.rgba.push_back(static_cast<std::uint8_t>(v));
        }
        own.textures.push_back(std::move(t));
    };
    picture("two colours", world::AlphaKind::opaque, [](int x) { return x < 32 ? std::array{200, 0, 0, 255} : std::array{0, 200, 0, 255}; });
    picture("slope", world::AlphaKind::smooth, [](int x) { return std::array{255, 255, 255, x * 255 / 63}; });
    picture("white", world::AlphaKind::opaque, [](int) { return std::array{255, 255, 255, 255}; });
    picture("black gloss", world::AlphaKind::smooth, [](int) { return std::array{0, 0, 0, 128}; });
    picture("grey gloss", world::AlphaKind::smooth, [](int) { return std::array{kGrey, kGrey, kGrey, 128}; });
    auto square = [&](const char *name, world::Material m, Vec4 colour) {
        m.name = name;
        own.materials.push_back(m);
        world::Mesh mesh;
        mesh.name = name;
        world::Submesh s;
        s.material = world::MaterialId{static_cast<std::uint32_t>(own.materials.size() - 1)};
        s.vertex_count = 4, s.index_count = 6;
        for (const auto &[y, z] : {std::pair{1.0f, -1.0f}, {-1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}}) mesh.vertices.push_back({{0, y, z}, {-1, 0, 0}, colour, {}});
        for (const world::Vertex &v : mesh.vertices) s.bounds.add(v.position);
        mesh.indices = {0, 1, 2, 2, 1, 3};
        mesh.bounds = s.bounds;
        mesh.submeshes.push_back(s);
        own.meshes.push_back(mesh);
        world::Model model;
        model.name = name, model.bounds = mesh.bounds, model.radius = 1.5f;
        model.lods.push_back({world::MeshId{static_cast<std::uint32_t>(own.meshes.size() - 1)}, world::kSmallestDrawn, false});
        own.models.push_back(model);
    };
    world::Material m;
    m.kind = world::MaterialClass::blend_lerp;
    m.writes_depth = water_writes_depth;
    square("water", m, {0, 0, 1, 0.5f});
    m.sorted = true, m.order = 1, m.writes_depth = true;
    square("fall", m, {1, 1, 1, 0.8f});
    m = {};
    m.kind = world::MaterialClass::road, m.texture = world::TextureId{black_gloss}, m.shine_texture = world::TextureId{white}, m.gloss_in_alpha = true;
    m.light.gloss_power = m.light.gloss_strength = 1, m.light.gloss_low = 0.5f, m.light.gloss_high = 0.8f;
    square("shining road", m, {1, 1, 1, 1});
    m.kind = world::MaterialClass::blend_add, m.writes_depth = false, m.layer = 1, m.order = 1;
    square("black mask", m, {1, 1, 1, 1});
    m.texture = world::TextureId{grey_gloss};
    square("grey mask", m, {1, 1, 1, 1});
    m = {};
    m.kind = world::MaterialClass::paint, m.texture = world::TextureId{black_gloss}, m.gloss_in_alpha = true;
    m.light.in_vertices = m.light.reflects_evenly = true, m.light.reflection_low = m.light.reflection_high = 1;
    square("mirror", m, {1, 1, 1, 1});
    return own;
}

struct Bench {
    const CardOf &info;
    const generated::Town &town;
    Card card;
    std::unique_ptr<render::Renderer> renderer;
    generated::Loaded loaded;
    world::LibraryId own;
    int width, height;

    Bench(const CardOf &which, core::JobPool &jobs, const generated::Town &t, int w = kWidth, int h = kHeight) : info(which), town(t), card(which), width(w), height(h)
    {
        auto made = render::Renderer::create({.api = info.api, .width = w, .height = h, .gpu = info.name, .jobs = &jobs, .checks = true});
        CHECK(made.ok());
        if (!made) return;
        renderer = std::move(*made);
        const auto library = renderer->add_library(own_library(true));
        CHECK(generated::load(*renderer, town, loaded) && library.ok());
        if (library) own = *library;
    }
    render::Frame town_with(const generated::Choice &choice) const { return generated::frame_at(loaded, town, 1, width, height, choice); }
    render::Frame street() const { return town_with({.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false}); }
    render::Frame nothing() const                       // black
    {
        render::Frame f = street();
        for (render::View &v : f.views) v.scenery.clear(), v.instances.clear();
        return f;
    }
    core::Image shown(const render::Frame &f, const char *name = nullptr)
    {
        CHECK(renderer->submit(f).ok());
        return card.picture(*renderer, name);
    }
    world::TextureRef picture(Own which) const { return {own, world::TextureId{which}}; }
    // A place so far ahead of the first view's camera, to its right and down of the middle.
    static Vec3 before(const render::Frame &f, float ahead, float right = 0, float down = 0)
    {
        const world::Camera &c = f.views.front().current;
        const Vec3 a = core::normalize(c.forward), r = core::normalize(core::cross(a, c.up)), d = core::cross(a, r);
        return c.position + a * ahead + r * right + d * down;
    }
    static render::ParticleBatch square(Vec3 at, float size, Vec4 colour, render::Blend blend = render::Blend::lerp, world::TextureRef texture = {})
    {
        render::ParticleBatch b;
        b.texture = texture, b.blend = blend, b.fogged = false;
        render::Particle p;
        p.position = p.previous_position = at;
        p.size = p.previous_size = {size, size};
        p.colour = p.previous_colour = colour;
        b.particles.push_back(p);
        return b;
    }
    // Two triangles facing the first view's camera.
    static render::WorldTriangles triangles(const render::Frame &f, float ahead, float side, float size, Vec4 colour, render::Blend blend = render::Blend::lerp)
    {
        render::WorldTriangles t;
        t.blend = blend, t.fogged = false;
        for (const auto &[x, y] : {std::pair{-0.5f, -0.5f}, {0.5f, -0.5f}, {-0.5f, 0.5f}, {0.5f, 0.5f}}) {
            const Vec3 p = before(f, ahead, side + x * size, y * size);
            t.vertices.push_back({p, p, colour, {x + 0.5f, y + 0.5f}});
        }
        t.indices = {0, 1, 2, 2, 1, 3};
        return t;
    }
    static render::Quad quad(Rect at, Vec4 colour, world::TextureRef texture = {})
    {
        render::Quad q;
        q.current = {render::QuadCorner{at.low, {0, 0}, colour}, render::QuadCorner{{at.high.x, at.low.y}, {1, 0}, colour}, render::QuadCorner{{at.low.x, at.high.y}, {0, 1}, colour},
                     render::QuadCorner{at.high, {1, 1}, colour}};
        q.previous = q.current;
        q.texture = texture;
        return q;
    }
};

bool tall(const generated::Town &town, std::uint32_t instance) { return town.scenery_assets[town.scenery[instance].model].bounds.high.z > 0.1f; }

float middle_of(const core::Image &p) { return colour_at(p, p.width / 2, p.height / 2).x; }

// Light that is added may count almost twice: the cores of sparks and explosions.
void added_light(Bench &b)
{
    const render::Frame bare = b.nothing();
    auto with = [&](bool particle, float strength) {
        render::Frame f = bare;
        const Vec4 colour{0.25f, 0.25f, 0.25f, strength};
        if (particle) f.particles.push_back(Bench::square(Bench::before(f, 4), 1, colour, render::Blend::add));
        else f.world_triangles.push_back(Bench::triangles(f, 4, 0, 1, colour, render::Blend::add));
        return middle_of(b.shown(f));
    };
    for (const bool particle : {true, false}) {
        const float once = with(particle, 1), more = with(particle, 1.8f);
        std::printf("%s: added light of 64 by %s: %.0f, 1.8 times as strong %.0f\n", b.info.called().c_str(), particle ? "a particle" : "triangles", once, more);
        CHECK(core::testing::near(once, 64, 1.5) && core::testing::near(more, 115, 2));
    }
}

// A square on the screen whose alpha is past 1 takes away from what is under it: the lighter the ground, the darker the lights of a cop's
// dash and the marks of the map stand on it.
void past_whole(Bench &b)
{
    constexpr int kGrounds[] = {20, 60, 105, 130, 180}, kGreen[] = {188, 149, 105, 81, 32};
    render::Frame f = b.nothing();
    const float w = static_cast<float>(b.width) / 6, h = static_cast<float>(b.height);
    const auto at = [&](int i, float from, float to) { return Rect{{w * (static_cast<float>(i) + 0.5f), h * from}, {w * (static_cast<float>(i) + 1.5f), h * to}}; };
    for (int i = 0; i < 5; ++i) {
        const float ground = static_cast<float>(kGrounds[i]) / 255;
        f.quads.push_back(Bench::quad(at(i, 0.2f, 0.8f), {ground, ground, ground, 1}));
        f.quads.push_back(Bench::quad(at(i, 0.4f, 0.6f), {1, 105.0f / 255, 0, 253.0f / 128}));
        f.quads.push_back(Bench::quad(at(i, 0.6f, 0.7f), {1, 105.0f / 255, 0, 1}));             // and one that is only whole
    }
    const core::Image shown = b.shown(f, "past_whole");
    for (int i = 0; i < 5; ++i) {
        const int x = static_cast<int>(w * static_cast<float>(i + 1));
        const Vec3 on = colour_at(shown, x, b.height / 2), whole = colour_at(shown, x, b.height * 13 / 20), ground = colour_at(shown, x, b.height * 3 / 10);
        std::printf("%s: a square of alpha 1.98 on %d: %.0f %.0f %.0f\n", b.info.called().c_str(), kGrounds[i], on.x, on.y, on.z);
        CHECK(on.x >= 254 && std::abs(on.y - static_cast<float>(kGreen[i])) <= 2 && on.z <= 1);
        CHECK(whole.x >= 254 && std::abs(whole.y - 105) <= 1 && whole.z <= 1 && std::abs(ground.y - static_cast<float>(kGrounds[i])) <= 1);
    }
}

// What is cut out by its alpha is there whole or not at all, by the picture's alpha times the colour's.
void cut_by_alpha(Bench &b)
{
    const render::Frame bare = b.nothing();
    auto particle = [&](float alpha) {
        render::Frame f = bare;
        f.particles.push_back(Bench::square(Bench::before(f, 4), 2, {0.8f, 0.8f, 0.8f, alpha}, render::Blend::lerp, b.picture(slope)));
        f.particles.back().alpha_cut = kCut;
        return b.shown(f, alpha == 1 ? "cut_particle" : nullptr);
    };
    const float w = static_cast<float>(b.width);
    auto flat = [&](float alpha) {
        render::Frame f = bare;
        f.quads.push_back(Bench::quad({{w / 4, 100}, {w * 3 / 4, 500}}, {0.8f, 0.8f, 0.8f, alpha}, b.picture(slope)));
        f.quads.back().alpha_cut = kCut;
        return b.shown(f, alpha == 1 ? "cut_quad" : nullptr);
    };
    // of a row through the middle: how many pixels are whole, and how many are neither whole nor nothing
    auto row = [&](const core::Image &p, int y) {
        std::array<int, 2> n{};
        for (int x = 0; x < p.width; ++x)
            if (const float v = colour_at(p, x, y).x; std::abs(v - 204) <= 1) ++n[0];
            else if (v > 1) ++n[1];
        return n;
    };
    const std::function<core::Image(float)> kinds[] = {particle, flat};
    for (const auto &kind : kinds) {
        const int y = &kind == kinds ? b.height / 2 : 300;
        const auto whole = row(kind(1), y), half = row(kind(0.5f), y), none = row(kind(0.3f), y);
        std::printf("%s: %s cut by its alpha: %d pixels of a row whole, at half its alpha %d, at 0.3 %d; %d and %d in between\n", b.info.called().c_str(),
                    &kind == kinds ? "a particle" : "a quad", whole[0], half[0], none[0], whole[1], half[1]);
        CHECK(whole[0] > 100 && core::testing::near(static_cast<float>(half[0]) / static_cast<float>(whole[0]), 0.25 / 0.625, 0.03));
        CHECK(none[0] == 0 && none[1] == 0 && whole[1] <= 2 && half[1] <= 2);
    }
}

// Between two steps a puff's drawing melts into the next one of its sheet.
void sheet_of_puffs(Bench &b)
{
    render::Frame f = b.nothing();
    f.particles.push_back(Bench::square(Bench::before(f, 4), 2, {1, 1, 1, 1}, render::Blend::lerp, b.picture(two_colours)));
    f.particles.back().particles[0].previous_uv = kLeft, f.particles.back().particles[0].uv = kRight;
    (void)b.shown(f);
    auto at = [&](float fraction) {
        CHECK(b.renderer->draw(fraction) == render::DrawResult::drawn);
        const auto p = b.renderer->read_picture();
        CHECK(p.ok());
        return p ? colour_at(*p, b.width / 2, b.height / 2) : Vec3{};
    };
    const Vec3 first = at(0), between = at(0.5f), last = at(1);
    std::printf("%s: a puff from red to green: %.0f %.0f, half way %.0f %.0f, then %.0f %.0f\n", b.info.called().c_str(), first.x, first.y, between.x, between.y, last.x, last.y);
    CHECK(first.x > 198 && first.y < 2 && last.x < 2 && last.y > 198 && core::testing::near(between.x, 100, 2) && core::testing::near(between.y, 100, 2));
}

// The see-through things that are sorted, light beams and waterfalls, are not in the paint: the reflections have none.
void no_beams_in_the_paint(Bench &b)
{
    render::Frame f = b.town_with({.mirror = false, .effects = false, .hud = false, .fog = false, .person = false});
    const core::Image without = b.shown(f);
    for (int i = 0; i < 6; ++i) {                       // a wall of them on each side of the first car
        world::Instance fence;
        fence.id = fence.owner = 7000 + static_cast<std::uint64_t>(i);
        fence.library = b.own, fence.model = world::ModelId{fall};
        const auto car = std::find_if(f.instances.begin(), f.instances.end(), [](const world::Instance &c) { return c.flags.has(world::InstanceFlag::car); });
        fence.current = core::rotation_z(core::kPi / 2) * core::Affine{{1, 0, 0}, {0, 4, 0}, {0, 0, 4}, {}};
        fence.current.origin = car->current.origin + Vec3{static_cast<float>(i % 3) * 3 - 3, i < 3 ? 4.0f : -4.0f, 1};
        fence.previous = fence.current;
        for (render::View &v : f.views)
            if (v.kind == render::ViewKind::reflection_face) v.instances.push_back({static_cast<std::uint32_t>(f.instances.size()), 0});
        f.instances.push_back(fence);
    }
    const Difference d = compare(without, b.shown(f, "beams_in_the_paint"));
    std::printf("%s: sorted see-through walls round a car change %zu pixels of its paint\n", b.info.called().c_str(), d.pixels);
    CHECK(d.pixels == 0);
}

// Fog lies over the sun as over what is behind it: all of it over the sky, little over what is near.
void sun_in_the_fog(Bench &b)
{
    struct Green {                      // the picture with the layer over all of it, and what the layer brought
        float sky = 0, street = 0, sky_more = 0, street_more = 0;
    };
    auto seen = [&](float fog, bool covers) {
        render::Frame f = b.street();
        f.views[0].fog = {{0.5f, 0.5f, 0.5f}, fog, 20, 900, 1};
        const core::Image without = b.shown(f);
        f.sun.position = Bench::before(f, 800, 0, -800 * std::tan(f.views[0].current.fov_y / 2) * 0.9f);              // where the sky is
        world::SunLayer layer;
        layer.size = {4, 4};
        layer.adds = !covers;
        layer.colour = {0.16f, 0.12f, 0.0f, 1};
        f.sun.layers.push_back(layer);
        const core::Image with = b.shown(f, fog > 0 && !covers ? "sun_in_the_fog" : nullptr);
        const int x = b.width / 2;
        const float sky = colour_at(with, x, 20).y, street = colour_at(with, x, b.height - 30).y;
        return Green{sky, street, sky - colour_at(without, x, 20).y, street - colour_at(without, x, b.height - 30).y};
    };
    const Green clear = seen(0, false), thick = seen(0.8f, false), covered = seen(0.8f, true);
    std::printf("%s: the sun's glare adds %.0f to the sky and %.0f to the street, in fog of 0.8 %.0f and %.0f\n", b.info.called().c_str(), clear.sky_more, clear.street_more, thick.sky_more, thick.street_more);
    CHECK(clear.sky_more > 25 && clear.street_more > 25);
    CHECK(core::testing::near(thick.sky_more, clear.sky_more * 0.2, 2) && core::testing::near(thick.street_more, clear.street_more, 1.5));
    CHECK(core::testing::near(covered.sky, (0.12 * 0.2 + 0.5 * 0.8) * 255, 1.5) && core::testing::near(covered.street, 0.12 * 255, 1.5));          // and one that covers
}

// What stands before the sun takes of it as much as of the spot round it: a pole a little, also one beside the middle.
void sun_behind_things(Bench &b)
{
    struct Bar {                        // from the sun, parts of the picture's height one player has
        float left, right, top, bottom;
    };
    constexpr Bar kNothing{5, 6, -9, 9};
    render::RenderSettings plain;
    plain.antialiasing = render::Antialiasing::off;
    b.renderer->set_settings(plain);
    const auto light = [&](const Bar &bar, int players, const char *name = nullptr) {
        render::Frame f = b.town_with({.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false, .players = players});
        for (render::View &v : f.views) v.scenery.clear(), v.instances.clear();
        f.sun.position = Bench::before(f, 800);
        world::SunLayer layer;
        layer.size = {1.2f, 1.2f}, layer.colour = {0, 0.8f, 0, 1};
        f.sun.layers.push_back(layer);
        const float height = 2 * 100 * std::tan(f.views[0].current.fov_y / 2) * static_cast<float>(players);          // of a whole picture at 100 metres
        render::WorldTriangles t;
        t.solid = true, t.fogged = false, t.views = render::only_in(render::ViewKind::main);
        for (const auto &[x, y] : {std::pair{bar.left, bar.top}, {bar.right, bar.top}, {bar.left, bar.bottom}, {bar.right, bar.bottom}}) {
            const Vec3 p = Bench::before(f, 100, x * height, y * height);
            t.vertices.push_back({p, p, {0.5f, 0, 0, 1}, {}});
        }
        t.indices = {0, 1, 2, 2, 1, 3};
        f.world_triangles.push_back(t);
        const core::Image p = b.shown(f, name);
        return colour_at(p, b.width / 2 + b.height / 5, b.height / players / 2).y;
    };
    for (const int players : {1, 2}) {
        const float whole = light(kNothing, players);
        const auto part = [&](const Bar &bar, const char *name = nullptr) { return light(bar, players, name) / whole; };
        const float pole = part({-0.01f, 0.01f, -9, 9}, players == 1 ? "sun_behind_a_pole" : nullptr), beside = part({0.02f, 0.04f, -9, 9}), beam = part({-9, 9, -0.01f, 0.01f}),
                    half = part({0, 9, -9, 9}), wall = part({-9, 9, -9, 9}), away = part({0.045f, 0.1f, -9, 9});
        std::printf("%s: of the sun's %.0f a pole leaves %.2f, one beside it %.2f, a beam %.2f, half a wall %.2f, a wall %.2f, one farther away %.2f\n", b.info.called().c_str(), whole,
                    pole, beside, beam, half, wall, away);
        CHECK(whole > 100 && core::testing::near(pole, 0.76, 0.05) && core::testing::near(beside, 0.76, 0.05) && core::testing::near(beam, 0.72, 0.05));
        CHECK(core::testing::near(half, 0.5, 0.04) && wall == 0 && away == 1);
    }
    b.renderer->set_settings({});
}

// The lens: what is sharp and what is soft goes by one over the distance; the softness is as wide on a large picture as on a small one;
// and the glow of light things is there with it.
void lens(Bench &b, core::JobPool &jobs)
{
    render::RenderSettings plain;
    plain.antialiasing = render::Antialiasing::off;
    b.renderer->set_settings(plain);
    render::Frame f = b.street();
    const core::Image sharp = b.shown(f);
    f.effects.blur_world = true;
    const core::Image soft = b.shown(f, "lens_all_soft");
    f.effects.blur_world = false;
    world::Camera &c = f.views[0].current;
    c.focus_near = 1.0f / 12, c.focus_far = 1.0f / 20, c.focus_fade = 24.0f / 2048 / 0.5f;
    f.views[0].previous = c;
    const core::Image focused = b.shown(f, "lens");
    const auto depth = b.renderer->read_depth(render::Depth::all);
    CHECK(depth.ok());
    if (!depth) return;
    std::size_t wrong = 0, told = 0;
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            const std::size_t i = static_cast<std::size_t>(y * b.width + x);
            const float a = world::softness(c, 1 / depth->values[i]);
            const Vec3 one = colour_at(sharp, x, y), other = colour_at(soft, x, y), want = one + (other - one) * a, is = colour_at(focused, x, y);
            told += std::abs(one.y - other.y) > 8;
            wrong += std::max({std::abs(want.x - is.x), std::abs(want.y - is.y), std::abs(want.z - is.z)}) > 3;
        }
    std::printf("%s: through the lens %zu pixels are not as soft as their distance says, of %zu that softness changes\n", b.info.called().c_str(), wrong, told);
    CHECK(told > 20000 && wrong < told / 200);

    // the width of a soft edge: from 16 to 84 of a hundred, twice the bell curve's deviation. That is 1.41 of the dots the game draws, of which 384
    // across and 448 down are as much as the picture is high
    auto edge = [&](Bench &on) {
        render::Frame square = on.nothing();
        square.world_triangles.push_back(Bench::triangles(square, 3, 0, 1, {1, 1, 1, 1}));
        square.effects.blur_world = true;
        const core::Image p = on.shown(square);
        auto width = [&](bool across) {
            float a = 0, z = 0, before = 0;
            for (int i = 0; i < (across ? on.width : on.height) / 2; ++i) {
                const float v = across ? colour_at(p, i, on.height / 2).x : colour_at(p, on.width / 2, i).x;
                if (before < 0.16f * 255 && v >= 0.16f * 255) a = static_cast<float>(i) - (v - 0.16f * 255) / std::max(v - before, 1.0f);
                if (before < 0.84f * 255 && v >= 0.84f * 255) z = static_cast<float>(i) - (v - 0.84f * 255) / std::max(v - before, 1.0f);
                before = v;
            }
            return (z - a) / 2;
        };
        return Vec2{width(true), width(false)};
    };
    {
        Bench larger(b.info, jobs, b.town, kWidth * 2, kHeight * 2);
        if (!larger.renderer) return;
        larger.renderer->set_settings(plain);
        const Vec2 small = edge(b), large = edge(larger);
        std::printf("%s: softness of %.1f by %.1f pixels, on a picture twice as large %.1f by %.1f\n", b.info.called().c_str(), small.x, small.y, large.x, large.y);
        CHECK(core::testing::near(small.x, 1.41 * kHeight / 384, 0.4) && core::testing::near(small.y, 1.41 * kHeight / 448, 0.4));
        CHECK(core::testing::near(large.x, 2.82 * kHeight / 384, 0.6) && core::testing::near(large.y, 2.82 * kHeight / 448, 0.6));
    }

    // bloom with and without a focus: the glow round a white square that is sharp
    auto glow = [&](bool focus) {
        render::Frame square = b.nothing();
        square.world_triangles.push_back(Bench::triangles(square, 3, 0, 1, {1, 1, 1, 1}));
        world::Camera &eye = square.views[0].current;
        if (focus) eye.focus_near = 1.0f / 2, eye.focus_far = 0, eye.focus_fade = 0.02f;
        square.views[0].previous = eye;
        render::RenderSettings settings = plain;
        b.renderer->set_settings(settings);
        const core::Image off = b.shown(square);
        settings.bloom = 1;
        b.renderer->set_settings(settings);
        const Difference d = compare(off, b.shown(square, focus ? "lens_and_bloom" : nullptr), 3);
        b.renderer->set_settings(plain);
        return d.pixels;
    };
    const std::size_t without = glow(false), with = glow(true);
    std::printf("%s: bloom changes %zu pixels, with a lens %zu\n", b.info.called().c_str(), without, with);
    CHECK(without > 3000 && with > without * 9 / 10 && with < without * 11 / 10);
    b.renderer->set_settings({});
}

// Two players: grey is one half's alone; the sun and its glare are as large as in a whole picture; a shadow and a shade may be one half's.
void halves(Bench &b)
{
    render::Frame f = b.town_with({.surroundings = false, .effects = false, .hud = false, .players = 2});
    const core::Image coloured = b.shown(f);
    auto main_of = [](render::Frame &of, render::ViewKind kind) -> render::View & { return *std::find_if(of.views.begin(), of.views.end(), [&](const render::View &v) { return v.kind == kind; }); };
    for (const bool second : {false, true}) {
        render::Frame grey = f;
        render::View &v = main_of(grey, second ? render::ViewKind::player_two : render::ViewKind::main);
        v.previous_grey = v.grey = 1;
        const core::Image p = b.shown(grey, second ? "grey_half" : nullptr);
        std::array<std::size_t, 2> colours{}, changed{};
        for (int y = 0; y < b.height; ++y)
            for (int x = 0; x < b.width; ++x) {
                const Vec3 c = colour_at(p, x, y), was = colour_at(coloured, x, y);
                const std::size_t half = y >= b.height / 2;
                colours[half] += std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}) > 1;
                changed[half] += !(c == was);
            }
        std::printf("%s: grey for player %d: %zu coloured pixels in that half, %zu changed in the other\n", b.info.called().c_str(), second + 1, colours[second], changed[!second]);
        CHECK(colours[second] == 0 && changed[!second] == 0 && changed[second] > 10000);
    }

    auto sun = [&](int players) {
        render::Frame s = b.town_with({.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false, .players = players});
        for (render::View &v : s.views) v.scenery.clear(), v.instances.clear();
        s.sun.position = Bench::before(s, 800);
        world::SunLayer layer;
        layer.size = {0.3f, 0.2f}, layer.colour = {1, 1, 0, 1};
        s.sun.layers.push_back(layer);
        const core::Image p = b.shown(s, players == 2 ? "sun_of_two" : nullptr);
        std::size_t n = 0;
        for (int y = 0; y < b.height / players; ++y)
            for (int x = 0; x < b.width; ++x) n += colour_at(p, x, y).x > 128;
        return n;
    };
    const std::size_t one = sun(1), two = sun(2);
    std::printf("%s: the sun of one player is %zu pixels, of two %zu\n", b.info.called().c_str(), one, two);
    CHECK(one > 20000 && core::testing::near(static_cast<double>(two) / static_cast<double>(one), 1, 0.02));

    // the shadows and the shades of the cars, in the second half alone
    render::Frame lone = f;
    for (render::Shadow &s : lone.shadows) s.views = render::only_in(render::ViewKind::player_two);
    const auto car = std::find_if(lone.instances.begin(), lone.instances.end(), [](const world::Instance &c) { return c.flags.has(world::InstanceFlag::car); });
    render::GroundShade shade;
    shade.previous = shade.current = car->current;
    shade.box = {{-3, -3, -1}, {3, 3, 0.2f}};
    shade.texture = b.loaded.movie;
    lone.ground_shades.push_back(shade);
    render::Frame none = lone;
    none.shadows.clear(), none.ground_shades.clear();
    lone.ground_shades[0].views = render::only_in(render::ViewKind::player_two);
    const core::Image p = b.shown(lone), q = b.shown(none);
    std::array<std::size_t, 2> differ{};
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) differ[y >= b.height / 2] += !(colour_at(p, x, y) == colour_at(q, x, y));
    std::printf("%s: shadows for player 2 alone: %zu pixels in the first half, %zu in the second\n", b.info.called().c_str(), differ[0], differ[1]);
    CHECK(differ[0] == 0 && differ[1] > 500);
}

// Triangles that are solid hide what is behind them, themselves too, whatever the order they come in.
void solid_triangles(Bench &b)
{
    render::Frame f = b.street();
    render::WorldTriangles t = Bench::triangles(f, 4, 0, 1, {1, 0, 0, 1});
    const render::WorldTriangles far = Bench::triangles(f, 4.5f, 0.3f, 1, {0, 1, 0, 1});
    for (const render::WorldVertex &v : far.vertices) t.vertices.push_back(v);
    t.indices.insert(t.indices.end(), {4, 5, 6, 6, 5, 7});
    t.solid = true;
    f.world_triangles.push_back(t);
    f.particles.push_back(Bench::square(Bench::before(f, 6), 3, {0, 0, 1, 1}));
    f.particles.back().order = 100;                     // drawn after all
    const core::Image p = b.shown(f, "solid_triangles");
    const Vec3 middle = colour_at(p, b.width / 2, b.height / 2), right = colour_at(p, b.width / 2 + b.width * 3 / 40, b.height / 2);
    std::printf("%s: solid triangles: %.0f %.0f %.0f in front, %.0f %.0f %.0f beside\n", b.info.called().c_str(), middle.x, middle.y, middle.z, right.x, right.y, right.z);
    CHECK(middle.x > 250 && middle.y < 5 && middle.z < 5 && right.x < 5 && right.y > 250 && right.z < 5);
}

// Water lets through what was drawn before it, and what comes later stays behind it.
void water_hides(Bench &b)
{
    auto with = [&](world::LibraryId library, bool foot, const char *name = nullptr) {
        render::Frame f = b.street();
        for (const OwnModel which : {water, fall}) {
            if (which == fall && !foot) continue;
            world::Instance i;
            i.id = i.owner = 8000 + which;
            i.library = library, i.model = world::ModelId{which};
            i.current.origin = Bench::before(f, which == water ? 5.0f : 7.0f);
            i.previous = i.current;
            f.views[0].instances.push_back({static_cast<std::uint32_t>(f.instances.size()), 0});
            f.instances.push_back(i);
        }
        return b.shown(f, name);
    };
    const auto writes_none = b.renderer->add_library(own_library(false));
    CHECK(writes_none.ok());
    if (!writes_none) return;
    const Vec3 alone = colour_at(with(b.own, false), b.width / 2, b.height / 2), hidden = colour_at(with(b.own, true, "water_hides"), b.width / 2, b.height / 2);
    const Vec3 through = colour_at(with(*writes_none, true), b.width / 2, b.height / 2);
    std::printf("%s: water over a waterfall's foot: %.0f, without the foot %.0f, water that writes no depth %.0f\n", b.info.called().c_str(), hidden.x, alone.x, through.x);
    CHECK(core::testing::near(hidden.x, alone.x, 1) && through.x > alone.x + 50);
    b.renderer->remove_library(*writes_none);
}

// Two sheets of water in one plane: which one lies on top is not left to the order the view lists them in, for that one goes by the
// camera's distance and they would flicker. Sorted ones at one depth: the first of the scenery's, as the game sorts them; else the last.
void two_waters(Bench &b)
{
    for (const bool sorted : {true, false}) {
        world::AssetLibrary sheets = own_library(false);
        for (const OwnModel which : {water, fall}) sheets.materials[which].sorted = sorted, sheets.materials[which].order = 1, sheets.materials[which].writes_depth = false;
        const auto library = b.renderer->add_library(sheets);
        CHECK(library.ok());
        if (!library) return;
        render::Frame f = b.nothing();
        std::vector<world::Instance> two(2);
        two[0].model = world::ModelId{water}, two[1].model = world::ModelId{fall};
        two[0].current.origin = two[1].current.origin = Bench::before(f, 5);
        if (!sorted) two[1].current.origin.y += 0.5f;
        for (world::Instance &i : two) i.library = *library, i.previous = i.current;
        const auto scenery = b.renderer->add_scenery(*library, two);
        CHECK(scenery.ok());
        if (!scenery) return;
        f.scenery = *scenery;
        auto listed = [&](std::vector<render::VisibleInstance> order) {
            f.views[0].scenery = std::move(order);
            return middle_of(b.shown(f));
        };
        const float in_turn = listed({{0, 0}, {1, 0}}), other_way = listed({{1, 0}, {0, 0}});
        std::printf("%s: two sheets of water, %s: %.0f, listed the other way %.0f\n", b.info.called().c_str(), sorted ? "sorted" : "not sorted", in_turn, other_way);
        CHECK(core::testing::near(in_turn, sorted ? 102 : 204, 2) && core::testing::near(in_turn, other_way, 1));
        b.renderer->remove_scenery(*scenery);
        b.renderer->remove_library(*library);
    }
}

// One of the squares in the first view.
void place(Bench &b, render::Frame &f, OwnModel which, const core::Affine &at)
{
    world::Instance i;
    i.id = i.owner = 9000 + f.instances.size();
    i.library = b.own, i.model = world::ModelId{which};
    i.current = i.previous = at;
    for (render::View &v : f.views) v.instances.push_back({static_cast<std::uint32_t>(f.instances.size()), 0});
    f.instances.push_back(i);
}

// Water writes its depth before the smoke over it is laid, so a cloud drawn small is weighed there against the water and not against the bed:
// it lies on one surface and is as smooth as over a road. Weighed against the bed it comes in squares, one texel to four pixels each way.
void smoke_over_water(Bench &b)
{
    render::Frame f = b.nothing();
    const Vec3 eye = f.views.front().current.position;
    const auto lying = [&](float height) { return core::Affine{{0, 0, -1}, {0, 20, 0}, {20, 0, 0}, {eye.x + 20, eye.y, height}}; };
    place(b, f, shining_road, lying(0));
    place(b, f, fall, lying(eye.z / 3));
    render::ParticleBatch cloud = b.town_with({}).particles.front();
    cloud.particles.clear();
    for (int i = 0; i < 160; ++i) {
        const auto some = [i](float by) { return static_cast<float>(i) * by - std::floor(static_cast<float>(i) * by); };          // evenly over the place, in no rows
        render::Particle p;
        p.position = p.previous_position = {eye.x + 4 + some(0.8192f) * 7, eye.y - 4 + some(0.671f) * 8, eye.z * (0.5f + some(0.5497f) * 0.2f)};
        p.size = p.previous_size = core::Vec2{1, 1} * (0.7f + some(0.4503f) * 0.6f);
        p.colour = p.previous_colour = {0, 0, 0, 0.25f};
        cloud.particles.push_back(p);
    }
    f.particles.push_back(cloud);
    b.renderer->set_settings({.antialiasing = render::Antialiasing::off, .particles = render::Quality::medium});
    const core::Image p = b.shown(f, "smoke_over_water");
    const bool drawn_small = b.renderer->times().smoke_smaller > 0;
    b.renderer->set_settings({});
    double at_edges = 0, within = 0;                    // how much a pixel differs from the one before it: where the next four texels begin; elsewhere
    for (int y = b.height * 5 / 8; y < p.height; ++y)
        for (int x = 4; x < p.width; ++x) (x % 4 == 2 ? at_edges : within) += std::abs(colour_at(p, x, y).x - colour_at(p, x - 1, y).x) / (x % 4 == 2 ? 1 : 3);
    std::printf("%s: smoke over water: a step of %.0f between squares of four pixels, %.0f within them\n", b.info.called().c_str(), at_edges, within);
    CHECK(drawn_small && at_edges > 2000 && at_edges < within * 1.5);
}

// What is see-through and not sorted, a wet road above all, is a part of the world though nothing solid is under it: the shade under a car
// lies on it, and fog covers it with all that shows through it by how far the road is.
void wet_road(Bench &b)
{
    const int x = b.width / 2, y = b.height / 2;
    render::Frame f = b.nothing();
    place(b, f, water, core::translation(Bench::before(f, 5)));
    const Vec3 bare = colour_at(b.shown(f), x, y);
    render::GroundShade shade;
    shade.previous = shade.current = {{0, 1, 0}, {0, 0, -1}, {-1, 0, 0}, Bench::before(f, 5, -0.5f)};
    shade.box = {{-2, -2, -1}, {2, 2, 1}};
    shade.texture = b.picture(two_colours), shade.strength = 0.5f;
    f.ground_shades.push_back(shade);
    const Vec3 shaded = colour_at(b.shown(f, "shade_on_a_wet_road"), x, y);
    std::printf("%s: a shade of red over see-through blue: %.0f %.0f %.0f, without it %.0f %.0f %.0f\n", b.info.called().c_str(), shaded.x, shaded.y, shaded.z, bare.x, bare.y, bare.z);
    CHECK(core::testing::near(bare.z, 128, 1.5) && core::testing::near(shaded.z, 64, 1.5) && core::testing::near(std::max(shaded.x, shaded.y), 100, 1.5));

    // the sky shows through; one near, where there is no fog yet, and one far
    render::Frame open = b.street();
    const world::Fog fog{{0.5f, 0.5f, 0.5f}, 0.8f, 20, 900, 1};
    const float tangent = std::tan(open.views[0].current.fov_y / 2);
    constexpr float kFar = 100;
    std::vector<render::VisibleInstance> &things = open.views[0].instances;
    open.views[0].scenery.clear();
    things.resize(1);                                   // the sky
    place(b, open, water, core::translation(Bench::before(open, 5, -1, -1.5f)));
    core::Affine away = core::translation(Bench::before(open, kFar, 30, -30));
    away.y = {0, 15, 0}, away.z = {0, 0, 15};
    place(b, open, water, away);
    const auto at = [&](const core::Image &p, float ahead, float right, float up) {
        const float pixels = static_cast<float>(b.height) / 2 / (tangent * ahead);
        return colour_at(p, x + static_cast<int>(right * pixels), y - static_cast<int>(up * pixels));
    };
    const core::Image clear = b.shown(open);
    open.views[0].fog = fog;
    const core::Image thick = b.shown(open, "wet_road_in_the_fog");
    const auto wrong = [&](Vec3 seen, Vec3 without, float cover) {
        const Vec3 d = seen - (without * (1 - cover) + fog.colour * (cover * 255));
        return std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
    };
    const float near_by = wrong(at(thick, 5, -1, 1.5f), at(clear, 5, -1, 1.5f), world::fog_cover(fog, 5)), far = wrong(at(thick, kFar, 30, 30), at(clear, kFar, 30, 30), world::fog_cover(fog, kFar)),
                sky = wrong(at(thick, 5, -3, 1.5f), at(clear, 5, -3, 1.5f), fog.amount);
    std::printf("%s: fog on a wet road is off by %.1f at 5 metres and %.1f at 100, on the sky beside it %.1f\n", b.info.called().c_str(), near_by, far, sky);
    CHECK(at(clear, 5, -1, 1.5f).x > 20 && world::fog_cover(fog, kFar) > 0.3f);
    CHECK(near_by < 2 && far < 2 && sky < 2);
}

// The sun's shine of a wet road is a surface of its own over it: the same light as a road's, and its own colour with it.
void wet_roads_shine(Bench &b)
{
    const auto of = [&](OwnModel which) {
        render::Frame f = b.nothing();
        place(b, f, which, core::translation(Bench::before(f, 5)));
        return middle_of(b.shown(f));
    };
    const float road = of(shining_road), black = of(black_mask), grey = of(grey_mask);
    std::printf("%s: the shine of a road is %.0f, of a wet one %.0f, with grey in it %.0f\n", b.info.called().c_str(), road, black, grey);
    CHECK(road > 50 && core::testing::near(black, road, 1.5) && core::testing::near(grey, road * (1 + kGrey / 255.0), 2));
}

// Where paint looks into a showroom's round picture: where the game's sphere mapper does. Its roots are quick ones, up to 6 % short by the number
// they are taken of, both for the mirrored direction and for the place, so bonnets and roofs show the lamps nearer to the middle. The picture
// here says its own columns in red and its rows in green; squares stand at three distances and lean away to the side and up.
void showroom_mirrors(Bench &b)
{
    constexpr int kSide = 256, kColumns = 7;
    constexpr std::array kAhead{5.0f, 8.0f, 12.9f};
    const auto room = b.renderer->add_picture(kSide, kSide);
    CHECK(room.ok());
    if (!room) return;
    std::vector<std::uint8_t> places;
    for (int i = 0; i < kSide * kSide; ++i) places.insert(places.end(), {static_cast<std::uint8_t>(i % kSide), static_cast<std::uint8_t>(i / kSide), 0, 255});
    b.renderer->update_picture(*room, places);
    b.renderer->set_settings({.ambient_occlusion = render::Quality::off});

    render::Frame f = b.nothing();
    f.surroundings = *room;
    const world::Camera &c = f.views.front().current;
    const Vec3 ahead = core::normalize(c.forward), right = core::normalize(core::cross(ahead, c.up)), down = core::cross(ahead, right);
    const float tangent = std::tan(c.fov_y / 2);
    struct Wanted {
        int x, y;
        Vec2 quick, exact;                              // the places in the picture, in its pixels
    };
    std::vector<Wanted> all;
    for (std::size_t row = 0; row < kAhead.size(); ++row)
        for (int column = 0; column < kColumns; ++column) {
            const float to_side = (static_cast<float>(column) - 3) * 0.45f, to_down = (static_cast<float>(row) - 1) * 0.6f, far = kAhead[row];     // of the picture's half height
            const Vec3 at = ahead * far + right * (to_side * tangent * far) + down * (to_down * tangent * far), back = core::normalize(at) * -1.0f;
            const Vec3 side = column % 2 ? right : down * -1.0f, lean = core::normalize(side - back * core::dot(side, back));
            const float angle = 0.35f + 0.17f * static_cast<float>(column);
            const Vec3 n = back * std::cos(angle) + lean * std::sin(angle);
            const Vec3 across = core::normalize(core::cross(n, right + down * 0.3f)), size{far * 0.03f, 0, 0};
            place(b, f, mirror, {n * -size.x, across * size.x, core::cross(n * -1.0f, across) * size.x, c.position + at});
            // vuiCalculateReflectionVectorsAndDecompressNormals, vuiSphericalEnvMapper
            const auto seen = [&](auto root) {
                Vec3 r = at - n * (2 * core::dot(at, n));
                r = r * root(core::dot(r, r));
                const Vec3 q{-core::dot(r, right), core::dot(r, down), 1 - core::dot(r, ahead)};
                const float k = root(core::dot(q, q)) * 0.5f;
                return Vec2{(q.x * k + 0.5f) * kSide - 0.5f, (q.y * k + 0.5f) * kSide - 0.5f};
            };
            const auto quick = [](float x) { return std::bit_cast<float>(static_cast<std::int32_t>(static_cast<float>(std::bit_cast<std::int32_t>(x)) * -0.5f + std::bit_cast<float>(0x4EBE6189u))); };
            const float half = static_cast<float>(b.height) / 2;
            all.push_back({static_cast<int>(static_cast<float>(b.width) / 2 + to_side * half), static_cast<int>(half + to_down * half), seen(quick), seen([](float x) { return 1 / std::sqrt(x); })});
        }
    const core::Image p = b.shown(f, "showroom_mirrors");
    b.renderer->set_settings({});
    b.renderer->remove_picture(*room);
    float most = 0, by_exact = 0;
    for (const Wanted &w : all) {
        const Vec3 seen = colour_at(p, w.x, w.y);
        const auto off = [&](Vec2 from) { return std::max(std::abs(seen.x - from.x), std::abs(seen.y - from.y)); };
        most = std::max(most, off(w.quick)), by_exact = std::max(by_exact, off(w.exact));
    }
    std::printf("%s: %zu mirrors in a showroom show places at most %.1f of %d away from the game's, %.1f from those by exact roots\n", b.info.called().c_str(), all.size(), most, kSide, by_exact);
    CHECK(most < 2 && by_exact > 5);
    // The filter the player chose counts for reflections as well: between the texels of a picture of eight stripes there is nothing with `nearest`.
    constexpr int kStripes = 8;
    const auto stripes = b.renderer->add_picture(kStripes, kStripes);
    CHECK(stripes.ok());
    if (!stripes) return;
    std::vector<std::uint8_t> bars;
    for (int k = 0; k < kStripes * kStripes; ++k) bars.insert(bars.end(), 3, k % 2 ? 255 : 0), bars.push_back(255);
    b.renderer->update_picture(*stripes, bars);
    const auto between = [&](render::TextureFilter filter) {
        b.renderer->set_settings({.ambient_occlusion = render::Quality::off, .filter = filter});
        render::Frame one = b.nothing();
        one.surroundings = *stripes;
        place(b, one, mirror, core::translation(Bench::before(one, 5)));
        const core::Image shown = b.shown(one);
        int n = 0;
        float low = 255, high = 0;
        for (int y = -20; y <= 20; ++y)
            for (int x = -20; x <= 20; ++x) low = std::min(low, colour_at(shown, b.width / 2 + x, b.height / 2 + y).x), high = std::max(high, colour_at(shown, b.width / 2 + x, b.height / 2 + y).x);
        for (int y = -20; y <= 20; ++y)
            for (int x = -20; x <= 20; ++x)
                if (const float v = colour_at(shown, b.width / 2 + x, b.height / 2 + y).x; v > low + 3 && v < high - 3) ++n;
        return n;
    };
    const int raw = between(render::TextureFilter::nearest), own = between(render::TextureFilter::own), smooth = between(render::TextureFilter::smooth);
    std::printf("%s: reflections between two texels: raw %d, own %d, smooth %d\n", b.info.called().c_str(), raw, own, smooth);
    CHECK(raw == 0 && own > 100 && smooth == own);
    b.renderer->set_settings({});
    b.renderer->remove_picture(*stripes);
}

// The cars' shadows on a street that is wet from side to side, as large as on a dry one: in the player's view and in the mirror.
void shadows_on_a_wet_street(Bench &b)
{
    const auto darker = [&](bool wet) {
        render::Frame f = b.town_with({.surroundings = false, .effects = false, .fog = false});
        if (wet) {
            for (render::View &v : f.views) std::erase_if(v.scenery, [&](const render::VisibleInstance &i) { return b.town.scenery[i.index].current.origin.z == 0 && !tall(b.town, i.index); });
            place(b, f, water, {{0, 0, -1}, {0, 20, 0}, {150, 0, 0}, {50, 0, 0.02f}});
        }
        render::Frame none = f;
        none.shadows.clear();
        const core::Image with = b.shown(f, wet ? "wet_street" : nullptr), without = b.shown(none);
        std::array<std::size_t, 2> n{};
        for (int py = 0; py < b.height; ++py)
            for (int px = 0; px < b.width; ++px) {
                const Vec3 d = colour_at(without, px, py) - colour_at(with, px, py);
                n[py < b.height * 12 / 100 && px > b.width * 3 / 8 && px < b.width * 5 / 8] += d.x + d.y + d.z > 12;
            }
        return n;
    };
    const auto dry = darker(false), wet = darker(true);
    std::printf("%s: the cars' shadows darken %zu pixels of a dry street and %zu of a wet one, in the mirror %zu and %zu\n", b.info.called().c_str(), dry[0], wet[0], dry[1], wet[1]);
    CHECK(dry[0] > 5000 && wet[0] > dry[0] * 8 / 10 && wet[0] < dry[0] * 12 / 10);
    CHECK(dry[1] > 30 && wet[1] > dry[1] * 7 / 10 && wet[1] < dry[1] * 13 / 10);
}

// A quad behind the world that is cut out to a part of the picture cuts nothing else: a menu's wall behind its car.
void cut_wall_behind_a_car(Bench &b)
{
    b.renderer->set_settings({.ambient_occlusion = render::Quality::off});              // all of it in one pass
    render::Frame f = b.town_with({.mirror = false, .surroundings = false, .hud = false, .fog = false, .person = false});
    const core::Image without = b.shown(f);
    const float w = static_cast<float>(b.width), h = static_cast<float>(b.height);
    f.clips.push_back({{0, 0}, {w / 8, h / 8}});
    f.back_quads.push_back(Bench::quad({{0, 0}, {w, h}}, {1, 0, 0, 1}));
    f.back_quads.back().clip = static_cast<std::uint16_t>(f.clips.size() - 1);
    const core::Image with = b.shown(f, "cut_wall_behind_a_car");
    b.renderer->set_settings({});
    std::size_t wall = 0, others = 0;
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x)
            if (!(colour_at(with, x, y) == colour_at(without, x, y))) ++(x <= b.width / 8 && y <= b.height / 8 ? wall : others);
    std::printf("%s: a wall behind a corner of the world changes %zu pixels there and %zu elsewhere\n", b.info.called().c_str(), wall, others);
    CHECK(wall > 100 && others == 0);
}

// A quad round the cars covers all of the world and nothing of a car: the grid of the choice of a car behind a bus.
void grid_round_a_car(Bench &b)
{
    b.renderer->set_settings({.antialiasing = render::Antialiasing::off, .ambient_occlusion = render::Quality::off});
    const generated::Choice street{.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false};
    generated::Choice busy = street;
    busy.cars = true;
    render::Frame f = b.town_with(busy);
    const core::Image without = b.shown(b.town_with(street)), cars = b.shown(f);
    const float w = static_cast<float>(b.width), h = static_cast<float>(b.height);
    f.round_quads.push_back(Bench::quad({{0, 0}, {w, h}}, {1, 0, 0, 1}));
    const core::Image with = b.shown(f, "grid_round_a_car");
    b.renderer->set_settings({});
    std::size_t covered = 0, left = 0, wrong = 0;
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            const Vec3 now = colour_at(with, x, y);
            if (now.x > 250 && now.y < 5 && now.z < 5) ++covered;
            else if (now == colour_at(cars, x, y) && !(now == colour_at(without, x, y))) ++left;            // a car, as it was
            else ++wrong;
        }
    std::printf("%s: a quad round the cars covers %zu pixels, leaves %zu of the cars and is wrong in %zu\n", b.info.called().c_str(), covered, left, wrong);
    CHECK(left > 1000 && covered > left && wrong < left / 100);
}

// grade.frag
Vec3 graded(Vec3 c, const render::RenderSettings &s)
{
    auto one = [&](float v) { return std::pow(std::clamp((v - 0.5f) * s.contrast + 0.5f + s.brightness, 0.0f, 1.0f), 1 / s.gamma); };
    c = {one(c.x), one(c.y), one(c.z)};
    const float grey = c.x * 0.299f + c.y * 0.587f + c.z * 0.114f;
    auto two = [&](float v, float wash) { return std::clamp(((grey + (v - grey) * s.saturation - 0.5f) * s.contrast_after + 0.5f) * wash, 0.0f, 1.0f); };
    return {two(c.x, s.red), two(c.y, s.green), two(c.z, s.blue)};
}

// The player's own colours are the finished picture's: also of what is added over it, taken off it or seen through.
void colours_of_everything(Bench &b)
{
    render::Frame f = b.town_with({.effects = false});
    const float w = static_cast<float>(b.width), h = static_cast<float>(b.height);
    f.quads.push_back(Bench::quad({{w * 0.1f, h * 0.3f}, {w * 0.3f, h * 0.6f}}, {0.5f, 0.1f, 0.0f, 0.6f}));
    f.quads.push_back(Bench::quad({{w * 0.4f, h * 0.3f}, {w * 0.6f, h * 0.6f}}, {0.4f, 0.2f, 0.0f, 1}));
    f.quads.back().blend = render::Blend::add;
    f.quads.push_back(Bench::quad({{w * 0.65f, h * 0.3f}, {w * 0.85f, h * 0.6f}}, {0.0f, 0.2f, 0.3f, 1}));
    f.quads.back().blend = render::Blend::take;
    b.renderer->set_settings({});
    const core::Image plain = b.shown(f);
    render::RenderSettings vivid;
    vivid.saturation = 1.5f, vivid.contrast = 1.2f, vivid.gamma = 1.2f, vivid.brightness = 0.05f, vivid.red = 0.9f;
    b.renderer->set_settings(vivid);
    const core::Image p = b.shown(f, "vivid");
    b.renderer->set_settings({});
    std::size_t wrong = 0;
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            const Vec3 want = graded(colour_at(plain, x, y) * (1 / 255.0f), vivid) * 255.0f, is = colour_at(p, x, y);
            wrong += std::max({std::abs(want.x - is.x), std::abs(want.y - is.y), std::abs(want.z - is.z)}) > 3;
        }
    std::printf("%s: %zu pixels are not the finished picture in the player's colours\n", b.info.called().c_str(), wrong);
    CHECK(wrong == 0);
}

// A photograph has the size the world is drawn at; the world may be drawn at a fifth of the window's size.
void sizes(Bench &b)
{
    const render::Frame f = b.town_with({});
    render::RenderSettings settings;
    for (const float scale : {0.2f, 1.5f}) {
        settings.resolution_scale = scale;
        b.renderer->set_settings(settings);
        CHECK(b.shown(f).width == b.width);
        const auto depth = b.renderer->read_depth(render::Depth::all);
        const auto photo = b.renderer->read_photo();
        const int wide = static_cast<int>(std::lround(static_cast<float>(b.width) * scale)), high = static_cast<int>(std::lround(static_cast<float>(b.height) * scale));
        CHECK(depth.ok() && depth->width == wide && depth->height == high);
        CHECK(photo.ok() && photo->width == wide && photo->height == high);
        if (photo.ok()) CHECK(core::write_png(file_of(scale > 1 ? "photo_large" : "photo_small", b.info.integrated, b.info.api), *photo));
        CHECK(b.shown(f).width == b.width);
    }
    b.renderer->set_settings({});
}

} // namespace

void test_light_rules(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    render::diagnostics() = {};
    Bench b(info, jobs, town);
    if (!b.renderer) return;
    added_light(b);
    past_whole(b);
    cut_by_alpha(b);
    sheet_of_puffs(b);
    no_beams_in_the_paint(b);
    sun_in_the_fog(b);
    sun_behind_things(b);
    lens(b, jobs);
    halves(b);
    solid_triangles(b);
    water_hides(b);
    two_waters(b);
    smoke_over_water(b);
    wet_road(b);
    wet_roads_shine(b);
    showroom_mirrors(b);
    shadows_on_a_wet_street(b);
    cut_wall_behind_a_car(b);
    grid_round_a_car(b);
    colours_of_everything(b);
    sizes(b);
    CHECK(core::logged_errors() == errors);
}
