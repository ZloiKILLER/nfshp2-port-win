// Every setting and every effect of the picture by itself, over one and the same place of the town: each changes the picture, and by
// Direct3D 11 it is the picture Vulkan makes (compare_the_two_ways in test_pictures.cpp goes by the names given here).
#include <algorithm>
#include <cmath>
#include <functional>

#include "core/log.h"
#include "picture_tools.h"
#include "test_pictures.h"

namespace {

using render::Antialiasing, render::Quality, render::TextureFilter;

struct Turn {                           // of what the picture is made of, one thing
    std::string name;
    std::function<void(render::RenderSettings &)> setting;
    std::function<void(render::Frame &)> frame;
};

// Without a boost's trail, which shows in what moves (test_effects), and Quality::medium of the particles, which only large clouds go by
// (test_small_smoke).
std::vector<Turn> turns()
{
    std::vector<Turn> t;
    const auto set = [&t](const char *name, std::function<void(render::RenderSettings &)> change) { t.push_back({name, std::move(change), {}}); };
    const auto show = [&t](std::string name, std::function<void(render::Frame &)> change) { t.push_back({std::move(name), {}, std::move(change)}); };
    const auto view = [&show](const char *name, std::function<void(render::View &)> change) {
        show(name, [change = std::move(change)](render::Frame &f) { change(*std::ranges::find(f.views, render::ViewKind::main, &render::View::kind)); });
    };
    set("edges_off", [](auto &s) { s.antialiasing = Antialiasing::off; });
    set("edges_fine", [](auto &s) { s.fine_edges = true; });
    set("edges_joined", [](auto &s) { s.antialiasing = Antialiasing::taa; });
    set("edges_joined_sharp", [](auto &s) { s.antialiasing = Antialiasing::taa, s.sharpness = 0.8f; });
    set("filter_nearest", [](auto &s) { s.filter = TextureFilter::nearest; });
    set("filter_own", [](auto &s) { s.filter = TextureFilter::own; });
    set("filter_plain", [](auto &s) { s.anisotropy = 1; });
    set("occlusion_off", [](auto &s) { s.ambient_occlusion = Quality::off; });
    set("occlusion_low", [](auto &s) { s.ambient_occlusion = Quality::low; });
    set("occlusion_medium", [](auto &s) { s.ambient_occlusion = Quality::medium; });
    set("occlusion_strong", [](auto &s) { s.occlusion_strength = 2; });
    set("shadows_off", [](auto &s) { s.shadows = Quality::off; });
    set("shadows_low", [](auto &s) { s.shadows = Quality::low; });
    set("shadows_medium", [](auto &s) { s.shadows = Quality::medium; });
    set("shadows_soft", [](auto &s) { s.shadow_softness = 3; });
    set("reflections_off", [](auto &s) { s.reflections = Quality::off; });
    set("reflections_low", [](auto &s) { s.reflections = Quality::low; });
    set("particles_low", [](auto &s) { s.particles = Quality::low; });
    set("bloom", [](auto &s) { s.bloom = 1; });
    set("brightness", [](auto &s) { s.brightness = 0.1f; });
    set("contrast", [](auto &s) { s.contrast = 1.3f; });
    set("contrast_after", [](auto &s) { s.contrast_after = 1.3f; });
    set("gamma", [](auto &s) { s.gamma = 1.3f; });
    set("saturation", [](auto &s) { s.saturation = 0.3f; });
    set("less_red", [](auto &s) { s.red = 0.5f; });
    set("half_as_fine", [](auto &s) { s.resolution_scale = 0.5f; });
    set("twice_as_fine", [](auto &s) { s.resolution_scale = 2; });
    view("focus", [](render::View &v) {
        for (world::Camera *c : {&v.previous, &v.current}) c->focus_near = 1 / 8.0f, c->focus_far = 1 / 12.0f, c->focus_fade = 0.04f;
    });
    view("grey", [](render::View &v) { v.previous_grey = v.grey = 1; });
    view("no_fog", [](render::View &v) { v.fog.amount = 0; });
    show("tint", [](render::Frame &f) { f.effects.tint = {1, 0.7f, 0.5f}; });
    show("blurred_world", [](render::Frame &f) { f.effects.blur_world = true; });
    show("chrome", [](render::Frame &f) { f.effects.chrome = 1; });
    show("no_sun", [](render::Frame &f) { f.sun = {}; });
    for (int look = 1; look <= 15; ++look) show("photo_look_" + std::to_string(look), [look](render::Frame &f) { f.effects.photo.look = look; });
    for (const int effect : {1, 2, 3, 4, 6})
        show("photo_effect_" + std::to_string(effect), [effect](render::Frame &f) { f.effects.photo = {.effect = effect, .date = 27 + 32 * 12 + 512 * 26, .minutes = 22 * 60}; });
    return t;
}

} // namespace

void test_every_effect(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    constexpr int kWide = kWidth / 2, kHigh = kHeight / 2;
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = kWide, .height = kHigh, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    Card card(info);
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    const render::Frame plain = generated::frame_at(loaded, town, 1, kWide, kHigh, {});
    const auto shown = [&](const Turn *turn, const char *name) {
        render::RenderSettings settings;
        render::Frame f = plain;
        if (turn && turn->setting) turn->setting(settings);
        if (turn && turn->frame) turn->frame(f);
        r.set_settings(settings);
        CHECK(r.submit(f).ok());
        return card.picture(r, name, settings.antialiasing == Antialiasing::taa ? 10 : 4);
    };
    const core::Image before = shown(nullptr, "every_plain");
    std::size_t least = before.rgba.size();
    std::string least_of;
    const std::vector<Turn> all = turns();
    for (const Turn &turn : all) {
        const core::Image now = shown(&turn, ("every_" + turn.name).c_str());
        const std::size_t changed = compare(before, now).pixels;
        if (changed < 40) std::printf("%s: %s changes %zu pixels\n", info.called().c_str(), turn.name.c_str(), changed);
        CHECK(changed >= 40);
        if (changed < least) least = changed, least_of = turn.name;
    }
    CHECK(compare(before, shown(nullptr, nullptr)).pixels == 0);           // nothing of it is left once it is off again
    std::printf("%s: %zu settings and effects, each changes the picture; the least, %s, %zu pixels\n", info.called().c_str(), all.size(), least_of.c_str(), least);
    CHECK(core::logged_errors() == errors);
}
