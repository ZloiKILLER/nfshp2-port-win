// Smoke, lamps' glows, sparks, flying leaves, marks on the road and the trail of a boost, each beside what it lies before, behind or on.
#include <algorithm>
#include <array>
#include <cmath>

#include "core/log.h"
#include "picture_tools.h"
#include "test_pictures.h"

namespace {

using core::Vec3;
using core::Vec4;
using core::testing::near;

struct Bench {
    const CardOf &info;
    const generated::Town &town;
    Card card;
    std::unique_ptr<render::Renderer> renderer;
    generated::Loaded loaded;
    world::TextureRef white;            // its alpha is 1 too

    Bench(const CardOf &which, core::JobPool &jobs, const generated::Town &t) : info(which), town(t), card(which)
    {
        auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
        CHECK(made.ok());
        if (!made) return;
        renderer = std::move(*made);
        world::AssetLibrary own;
        own.name = "effects";
        world::Texture t1;
        t1.name = "white", t1.width = t1.height = 8, t1.levels = 1, t1.alpha = world::AlphaKind::smooth;
        t1.rgba.assign(8 * 8 * 4, 255);
        own.textures.push_back(std::move(t1));
        const auto library = renderer->add_library(own);
        CHECK(generated::load(*renderer, town, loaded) && library.ok());
        if (library) white = {*library, world::TextureId{0}};
        renderer->set_settings(plain());
    }
    static render::RenderSettings plain()
    {
        render::RenderSettings s;
        s.ambient_occlusion = render::Quality::off, s.antialiasing = render::Antialiasing::off;
        return s;
    }
    render::Frame street(bool cars) const
    {
        return generated::frame_at(loaded, town, 1, kWidth, kHeight, {.cars = cars, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
    }
    render::Frame nothing() const                       // black
    {
        render::Frame f = street(false);
        for (render::View &v : f.views) v.scenery.clear(), v.instances.clear();
        return f;
    }
    core::Image shown(const render::Frame &f, const char *name = nullptr)
    {
        CHECK(renderer->submit(f).ok());
        return card.picture(*renderer, name);
    }
    float middle(const render::Frame &f) { return colour_at(shown(f), kWidth / 2, kHeight / 2).x; }

    static Vec3 before(const render::Frame &f, float ahead)
    {
        const world::Camera &c = f.views.front().current;
        return c.position + core::normalize(c.forward) * ahead;
    }
    render::ParticleBatch squares(const render::Frame &f, std::initializer_list<float> ahead, float size, Vec4 colour, render::Blend blend = render::Blend::lerp) const
    {
        render::ParticleBatch b;
        b.texture = white, b.blend = blend, b.fogged = false, b.order = 6;
        for (const float a : ahead) {
            render::Particle p;
            p.position = p.previous_position = before(f, a);
            p.size = p.previous_size = {size, size};
            p.colour = p.previous_colour = colour;
            b.particles.push_back(p);
        }
        return b;
    }
};

// The game keeps so much of the picture before thirty times a second: the same is left after the same time however many pictures there
// were, and nothing at all when it is long over.
void trail_by_time(Bench &b)
{
    constexpr float kKept = 0.78f, kLight = 0.8f;       // a boost's, at the picture's edge
    for (const double rate : {60.0, 144.0}) {
        double now = 1;
        auto picture = [&](bool lit) {
            render::Frame f = b.nothing();
            f.previous_seconds = now, f.seconds = now += 1 / rate;
            for (render::View &v : f.views) v.trail = {b.white, kKept, kKept};
            if (lit) f.particles.push_back(b.squares(f, {4}, 20, {kLight, kLight, kLight, 1}));
            CHECK(b.renderer->submit(f).ok() && b.renderer->draw(1) == render::DrawResult::drawn);
        };
        auto seen = [&] {                               // a picture more, of the same moment: all is kept
            const auto p = b.renderer->read_picture();
            CHECK(p.ok());
            return p ? colour_at(*p, kWidth / 2, kHeight / 2).x : -1;
        };
        picture(true);
        const float first = seen();
        const int count = static_cast<int>(rate / 10);
        for (int i = 0; i < count; ++i) picture(false);
        const float after = seen(), wanted = kLight * 255 * std::pow(kKept, 30 * static_cast<float>(count / rate));
        for (int i = 0; i < static_cast<int>(rate * 1.5); ++i) picture(false);
        const float at_last = seen();
        std::printf("%s: a trail at %.0f pictures a second: %.0f, %.0f after a tenth of one (%.1f by the game), %.0f at last\n", b.info.called().c_str(), rate, first, after, wanted, at_last);
        CHECK(near(first, kLight * 255, 1) && near(after, wanted, 2) && at_last <= 1);
    }
    CHECK(b.renderer->submit(b.nothing()).ok() && b.renderer->draw(1) == render::DrawResult::drawn);
}

// A glow lies behind the whole of a cloud whose middle is nearer and before the whole of the others; and the cloud stays one, large enough
// for a smaller picture of its own.
void glow_among_clouds(Bench &b)
{
    const render::Frame bare = b.nothing();
    render::RenderSettings s = Bench::plain();
    s.particles = render::Quality::medium;
    b.renderer->set_settings(s);
    auto with = [&](bool cloud, float glow) {
        render::Frame f = bare;
        if (cloud) {
            f.particles.push_back(b.squares(f, {4, 4.1f, 4.2f, 9, 9.1f}, 6, {0, 0, 0, 0.2f}));            // its middle is 5.2 metres ahead
            f.particles.back().soft_depth = 0.4f;
        }
        if (glow > 0) {
            f.particles.push_back(b.squares(f, {glow}, 1, {0.8f, 0.8f, 0.8f, 1}, render::Blend::add));
            f.particles.back().around_clouds = true;
        }
        CHECK(b.renderer->submit(f).ok());
        return colour_at(b.card.picture(*b.renderer, nullptr, 6), kWidth / 2, kHeight / 2).x;
    };
    const float alone = with(false, 6), behind = with(true, 6);
    const render::FrameTimes one = b.renderer->times();
    const float in_front = with(true, 5);
    const render::FrameTimes other = b.renderer->times();
    std::printf("%s: a glow of %.0f: %.0f behind a cloud's middle, %.0f before it; of %.2f screens of smoke %.2f and %.2f in a smaller picture\n", b.info.called().c_str(), alone, behind, in_front, one.smoke, one.smoke_smaller,
                other.smoke_smaller);
    CHECK(near(alone, 204, 1) && near(behind, 204 * std::pow(0.8f, 5.0f), 3) && near(in_front, 204, 1));
    CHECK(one.smoke > 1 && one.smoke_smaller == one.smoke && other.smoke_smaller == other.smoke);
    b.renderer->set_settings(Bench::plain());
}

// Flying leaves hide the smoke behind them and are under the smoke before them.
void leaf_in_smoke(Bench &b)
{
    const render::Frame bare = b.nothing();
    auto with = [&](float smoke, render::Quality quality) {
        render::Frame f = bare;
        f.particles.push_back(b.squares(f, {4}, 1, {0.2f, 0.2f, 0.2f, 1}));
        f.particles.back().alpha_cut = 0.375f, f.particles.back().order = 0;
        if (smoke > 0) {
            f.particles.push_back(b.squares(f, {smoke}, 6, {1, 1, 1, 0.5f}));
            f.particles.back().soft_depth = 0.4f;
        }
        render::RenderSettings s = Bench::plain();
        s.particles = quality;
        b.renderer->set_settings(s);
        return b.middle(f);
    };
    for (const render::Quality quality : {render::Quality::low, render::Quality::medium, render::Quality::high}) {
        const float alone = with(0, quality), behind = with(6, quality), before = with(3, quality);
        std::printf("%s: a leaf of %.0f: %.0f with smoke behind it, %.0f with smoke before it\n", b.info.called().c_str(), alone, behind, before);
        CHECK(near(alone, 51, 1) && near(behind, 51, 1) && near(before, 153, 2));
    }
    b.renderer->set_settings(Bench::plain());
}

// A spark is as bright where it touches a surface as elsewhere; a cloud fades there.
void spark_at_a_wall(Bench &b)
{
    const render::Frame bare = b.nothing();
    auto with = [&](float soft) {
        render::Frame f = bare;
        f.particles.push_back(b.squares(f, {4.05f}, 6, {0, 0, 0, 1}));
        f.particles.back().alpha_cut = 0.375f;                                              // a wall
        f.particles.push_back(b.squares(f, {4}, 0.2f, {0.8f, 0.8f, 0.8f, 1}, render::Blend::add));
        f.particles.back().soft_depth = 0.4f, f.particles.back().particles[0].soft = soft;
        return b.middle(f);
    };
    const float spark = with(0), cloud = with(1);
    std::printf("%s: five centimetres before a wall: a spark %.0f, a cloud %.0f\n", b.info.called().c_str(), spark, cloud);
    CHECK(near(spark, 204, 1) && near(cloud, 204 / 8.0f, 3));
}

// Marks on the ground lie under the cars' shadows, and under the cars.
void marks_in_the_shade(Bench &b)
{
    auto with = [&](int order, bool shadows, const char *name = nullptr) {
        render::Frame f = b.street(true);
        if (!shadows) f.shadows.clear(), f.ground_shades.clear();
        const auto car = std::find_if(f.instances.begin(), f.instances.end(), [](const world::Instance &c) { return c.flags.has(world::InstanceFlag::car); });
        CHECK(car != f.instances.end());
        const Vec3 at = car->current.origin;
        render::WorldTriangles mark;
        mark.order = order, mark.depth_bias = 0.03f;
        for (const auto &[x, y] : {std::pair{-8.0f, -8.0f}, {8.0f, -8.0f}, {-8.0f, 8.0f}, {8.0f, 8.0f}}) {
            const Vec3 p{at.x + x, at.y + y, 0.05f};
            mark.vertices.push_back({p, p, {0.8f, 0.8f, 0.2f, 1}, {}});
        }
        mark.indices = {0, 1, 2, 2, 1, 3};
        f.world_triangles = {mark};
        return b.shown(f, name);
    };
    auto darker = [&](int order, const char *name) {
        const core::Image lit = with(order, false), shaded = with(order, true, name);
        std::array<std::size_t, 2> n{};                 // of the mark; of it, in the shade
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x)
                if (const Vec3 c = colour_at(lit, x, y); near(c.x, 204, 2) && near(c.y, 204, 2) && near(c.z, 51, 2)) ++n[0], n[1] += colour_at(shaded, x, y).x < 180;
        return n;
    };
    const auto ground = darker(-5, "marks_in_the_shade"), over = darker(5, nullptr);
    std::printf("%s: of %zu pixels of a mark on the ground %zu are in a car's shadow; of one over all, %zu, %zu\n", b.info.called().c_str(), ground[0], ground[1], over[0], over[1]);
    CHECK(ground[0] > 5000 && ground[1] > 500 && over[1] == 0);
}

} // namespace

void test_effects(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Bench b(info, jobs, town);
    if (!b.renderer) return;
    for (const auto part : {trail_by_time, glow_among_clouds, leaf_in_smoke, spark_at_a_wall, marks_in_the_shade}) part(b);
    CHECK(core::logged_errors() == errors);
}
