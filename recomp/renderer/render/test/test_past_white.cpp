// A screen that shows more than white, without one: the switch to it and back, what shines lighter than white, what stays as it is, and
// that no step on the way to the finished picture cuts it off.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>

#include "core/log.h"
#include "picture_tools.h"
#include "render/diagnostics.h"
#include "test_pictures.h"

namespace {

using render::Antialiasing, render::Quality;

constexpr float kPeak = 4;                              // times white

float written(float light) { return 1.055f * std::pow(light, 1 / 2.4f) - 0.055f; }     // sRGB's curve, carried on

struct Lit {
    float middle = 0, most = 0;
    std::vector<float> all;
};

Lit light_of(render::Renderer &r)
{
    for (int i = 0; i < 3; ++i) CHECK(r.draw(1) == render::DrawResult::drawn);
    auto read = r.read_light();
    CHECK(read.ok());
    if (!read) return {};
    Lit out{.all = std::move(*read)};
    bool sound = true;
    for (std::size_t i = 0; i < out.all.size(); ++i) {
        if (i % 4 == 3) continue;
        sound &= std::isfinite(out.all[i]) && out.all[i] >= 0;
        out.most = std::max(out.most, out.all[i]);
    }
    CHECK(sound);
    out.middle = out.all[(static_cast<std::size_t>(kHeight / 2) * kWidth + kWidth / 2) * 4];
    return out;
}

// Without its smoke: forty thin layers over each other come out up to 6 of 255 apart where each is rounded to a whole one.
render::Frame town_at(const generated::Loaded &loaded, const generated::Town &town)
{
    render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.hud = false});
    std::erase_if(f.particles, [](const render::ParticleBatch &b) { return b.blend == render::Blend::lerp; });
    return f;
}

// A square of light in the middle of a dark picture.
render::Frame square(const generated::Loaded &loaded, const generated::Town &town, world::TextureRef texture)
{
    render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
    for (render::View &v : f.views) v.scenery.clear(), v.instances.clear();
    const world::Camera &c = f.views.front().current;
    render::ParticleBatch b;
    b.texture = texture, b.blend = render::Blend::add, b.fogged = false, b.order = 6;
    render::Particle p;
    p.position = p.previous_position = c.position + core::normalize(c.forward) * 6;
    p.size = p.previous_size = {3, 3};
    p.colour = p.previous_colour = {1, 1, 1, 1};
    b.particles.push_back(p);
    f.particles.push_back(b);
    return f;
}

} // namespace

void test_past_white(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    render::diagnostics().past_white_alone = true;
    const struct Back {
        ~Back() { render::diagnostics().past_white_alone = false; }
    } back;
    const auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    world::AssetLibrary own;
    own.name = "lights";
    for (const world::LightSource light : {world::LightSource::none, world::LightSource::glare, world::LightSource::spark}) {
        world::Texture t;
        t.name = "white", t.width = t.height = 8, t.levels = 1, t.alpha = world::AlphaKind::smooth, t.light_source = light;
        t.rgba.assign(8 * 8 * 4, 255);
        own.textures.push_back(std::move(t));
    }
    const auto library = r.add_library(own);
    CHECK(library.ok());
    if (!library) return;
    const auto white = [&](std::uint32_t kind) { return world::TextureRef{*library, world::TextureId{kind}}; };

    render::RenderSettings plain;
    plain.antialiasing = Antialiasing::off;
    plain.hdr_paper_white = 200, plain.hdr_peak = 200 * kPeak;
    render::RenderSettings bright = plain;
    bright.hdr = true;
    r.set_settings(plain);
    Card card(info);

    CHECK(r.submit(town_at(loaded, town)).ok());
    const core::Image before = card.picture(r, nullptr);
    CHECK(!r.read_light().ok());
    const auto start = std::chrono::steady_clock::now();
    r.set_settings(bright);
    const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    CHECK(r.draw(1) == render::DrawResult::drawn);      // of the step from before the switch, its mirror too
    CHECK(r.submit(town_at(loaded, town)).ok());
    const Lit lit = light_of(r);
    std::size_t over = 0, darker = 0;
    for (std::size_t i = 0; i < std::min(lit.all.size(), before.rgba.size()); ++i) {
        if (i % 4 == 3) continue;
        over += lit.all[i] > 1.004f;
        darker += lit.all[i] * 255 < static_cast<float>(before.rgba[i]) - 2;
    }
    std::printf("%s: on to more than white in %.0f ms: %zu colours lighter than white, %zu darker than without; the lightest %.3f\n", info.called().c_str(), took, over, darker, lit.most);
    CHECK(over > 0 && darker == 0 && lit.most <= written(kPeak) + 0.01f);
    r.set_settings(plain);
    CHECK(r.draw(1) == render::DrawResult::drawn);
    CHECK(r.submit(town_at(loaded, town)).ok());
    const Difference d = compare(card.picture(r, nullptr), before, 0);
    CHECK(d.most == 0);

    // White paper is white, a flare a little lighter, a spark comes to the screen's peak; and so it stays whatever the picture goes through.
    const struct Way {
        const char *name;
        std::function<void(render::RenderSettings &)> setting;
        std::function<void(render::Frame &)> frame;
    } ways[] = {
        {"plain", {}, {}},
        {"smaa", [](auto &s) { s.antialiasing = Antialiasing::smaa; }, {}},
        {"smaa, finer", [](auto &s) { s.antialiasing = Antialiasing::smaa, s.resolution_scale = 1.5f; }, {}},
        {"taa", [](auto &s) { s.antialiasing = Antialiasing::taa; }, {}},
        {"taa, sharp", [](auto &s) { s.antialiasing = Antialiasing::taa, s.sharpness = 0.8f; }, {}},
        {"bloom", [](auto &s) { s.bloom = 0.05f; }, {}},
        {"particles low", [](auto &s) { s.particles = Quality::low; }, {}},
        {"colours", [](auto &s) { s.gamma = 1.2f; }, {}},
        {"photo", {}, [](render::Frame &f) { f.effects.photo.look = 7; }},
        {"photo, smaa", [](auto &s) { s.antialiasing = Antialiasing::smaa; }, [](render::Frame &f) { f.effects.photo.look = 7; }},
    };
    for (const Way &w : ways) {
        render::RenderSettings s = bright;
        if (w.setting) w.setting(s);
        r.set_settings(s);
        float seen[3];
        for (std::uint32_t kind = 0; kind < 3; ++kind) {
            render::Frame f = square(loaded, town, white(kind));
            if (w.frame) w.frame(f);
            CHECK(r.submit(f).ok());
            seen[kind] = light_of(r).middle;
        }
        std::printf("%s, %s: white %.3f, a flare %.3f, a spark %.3f of %.3f\n", info.called().c_str(), w.name, seen[0], seen[1], seen[2], written(kPeak));
        CHECK(core::testing::near(seen[0], 1, 0.03f) && seen[1] > 1.02f && seen[1] < 1.15f && core::testing::near(seen[2], written(kPeak), 0.02f));
    }
    // Where the game asks for no more than white (the menus) there is none.
    render::RenderSettings menu = bright;
    menu.past_white = false;
    r.set_settings(menu);
    CHECK(r.submit(square(loaded, town, white(2))).ok());
    CHECK(core::testing::near(light_of(r).most, 1, 0.001f));
}
