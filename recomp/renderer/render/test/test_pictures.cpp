#include "test_pictures.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <utility>

#include "core/log.h"
#include "core/testing.h"
#include "generated_scene.h"
#include "picture_tools.h"
#include "render/diagnostics.h"

namespace {

void test_card(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    render::diagnostics() = {};
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    CHECK(r.device().name == info.name);
    CHECK(r.draw(1) == render::DrawResult::skipped);    // nothing was submitted
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    std::vector<std::uint8_t> movie(64 * 32 * 4);
    for (std::size_t i = 0; i < movie.size(); i += 4) movie[i] = static_cast<std::uint8_t>(i / 4 % 64 * 4), movie[i + 1] = 80, movie[i + 2] = static_cast<std::uint8_t>(i / 256 * 8), movie[i + 3] = 255;
    r.update_picture(loaded.movie, movie);
    auto submit = [&](double seconds, const generated::Choice &choice = {}, int width = kWidth, int height = kHeight) { CHECK(r.submit(generated::frame_at(loaded, town, seconds, width, height, choice)).ok()); };

    // everything at once; what the card culls and what the processor culls is the same picture, with and without looking behind things
    submit(1);
    const core::Image shown = card.picture(r, "town");  // the way this card is served by itself
    render::diagnostics().cull_on = render::CullOn::card;
    const core::Image all = card.picture(r, "town_hidden_left_out");
    if (shown.rgba.empty() || all.rgba.empty()) return;
    render::diagnostics().occlusion = false;
    const core::Image no_occlusion = card.picture(r, "town_nothing_hidden");
    render::diagnostics().cull_on = render::CullOn::processor;
    const core::Image processor = card.picture(r, "town_processor");
    render::diagnostics() = {.cull_on = render::CullOn::card};
    const Difference a = compare(all, no_occlusion), b = compare(no_occlusion, processor);
    CHECK(compare(shown, all).pixels == 0);
    std::printf("%s: occlusion %d/%zu, processor %d/%zu\n", info.called().c_str(), a.most, a.pixels, b.most, b.pixels);
    CHECK(a.pixels == 0);
    CHECK(b.pixels == 0);

    // a moving camera, from picture to picture: nothing visible is ever missing, though what was hidden comes into view
    for (int i = 0; i < 6; ++i) {
        const double seconds = 2 + i * 0.4;
        submit(seconds);
        const auto with = r.read_picture();             // the first of this place: what it knows as seen is from the place before
        render::diagnostics().occlusion = false;
        const auto without = r.read_picture();
        render::diagnostics().occlusion = true;
        CHECK(with.ok() && without.ok() && compare(*with, *without).pixels == 0);
    }
    render::diagnostics() = {};

    // the depth ambient occlusion reads knows no cars
    submit(1);
    CHECK(r.draw(1) == render::DrawResult::drawn);
    const auto world_depth = r.read_depth(render::Depth::world), all_depth = r.read_depth(render::Depth::all);
    CHECK(world_depth.ok() && all_depth.ok());
    if (world_depth && all_depth) {
        std::size_t nearer = 0, farther = 0;
        for (std::size_t i = 0; i < all_depth->values.size(); ++i) {
            nearer += all_depth->values[i] < world_depth->values[i] - 0.01f;
            farther += all_depth->values[i] > world_depth->values[i] + 0.01f;
        }
        CHECK(nearer > 5000 && farther == 0);
        CHECK(all_depth->values[640] > 1900);           // the sky
    }

    // shadows darken the road, and nothing else changes
    submit(1, {.effects = false, .hud = false});
    const core::Image plain = card.picture(r, "cars");
    render::RenderSettings settings;
    settings.shadows = render::Quality::off;
    r.set_settings(settings);
    const core::Image unshadowed = card.picture(r, "cars_no_shadow");
    if (plain.rgba.empty() || unshadowed.rgba.empty()) return;
    int brighter = 0, darker = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            const core::Vec3 d = colour_at(plain, x, y) - colour_at(unshadowed, x, y);
            brighter += d.x + d.y + d.z > 12;
            darker += d.x + d.y + d.z < -12;
        }
    CHECK(darker > 1500 && brighter < darker / 50);
    // a tunnel's lamps: the same, and the roof's edge ends them
    submit(1, {.effects = false, .hud = false, .lamps = true});
    const core::Image unlit = card.picture(r, nullptr);
    r.set_settings({});
    const core::Image lamps = card.picture(r, "cars_lamps");
    if (unlit.rgba.empty() || lamps.rgba.empty()) return;
    brighter = darker = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            const core::Vec3 d = colour_at(lamps, x, y) - colour_at(unlit, x, y);
            brighter += d.x + d.y + d.z > 12;
            darker += d.x + d.y + d.z < -12;
        }
    CHECK(darker > 1500 && brighter < darker / 50);

    // every setting, in turn
    settings = {};
    settings.ambient_occlusion = render::Quality::off;
    settings.antialiasing = render::Antialiasing::off;
    settings.reflections = render::Quality::off;
    settings.particles = render::Quality::low;
    settings.anisotropy = 1;
    r.set_settings(settings);
    submit(1);
    card.picture(r, "town_plain");
    settings = {};
    settings.bloom = 1;
    settings.resolution_scale = 1.5f;
    settings.saturation = 1.2f;
    r.set_settings(settings);
    card.picture(r, "town_bloom_large");
    settings = {};
    r.set_settings(settings);
    render::Frame soft = generated::frame_at(loaded, town, 1, kWidth, kHeight);
    soft.effects.blur_world = true;
    for (render::View &v : soft.views) v.grey = v.previous_grey = 0.7f;
    CHECK(r.submit(soft).ok());
    card.picture(r, "town_soft");

    // straight up: the glow lies over the dome, which shows through it and is alone at its rim
    render::Frame up = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.effects = false, .hud = false, .fog = false});
    for (render::View &v : up.views)
        if (v.kind == render::ViewKind::main) v.current.forward = {0, 0, 1}, v.current.up = {-1, 0, 0}, v.current.position.z = 60, v.current.fov_y = 1.9f, v.previous = v.current;
    CHECK(r.submit(up).ok());
    if (const core::Image sky = card.picture(r, "sky"); !sky.rgba.empty()) {
        const float middle = colour_at(sky, kWidth / 2, kHeight / 2).z, rim = colour_at(sky, kWidth / 2 - kHeight * 9 / 20, kHeight / 2).z;
        std::printf("%s: blue of the sky %.0f in the middle, %.0f at the glow's rim\n", info.called().c_str(), middle, rim);
        CHECK(middle < rim * 0.85f && middle > rim * 0.4f);
    }

    // the picture moved to the side; the picture before kept at the edges
    render::Frame moved = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.effects = false, .hud = false});
    CHECK(r.submit(moved).ok());
    const core::Image still = card.picture(r, nullptr);
    for (render::View &v : moved.views)
        if (v.kind == render::ViewKind::main) v.shift = 0.25f;
    CHECK(r.submit(moved).ok());
    const core::Image shifted = card.picture(r, "town_shifted");
    CHECK(compare(still, shifted).pixels > 10000);
    auto with_trail = [&](double seconds, float kept, int warm_up = 3) {
        render::Frame f = generated::frame_at(loaded, town, seconds, kWidth, kHeight, {.effects = false, .hud = false});
        for (render::View &v : f.views)
            if (v.kind == render::ViewKind::main) v.trail = {loaded.movie, kept, kept};
        CHECK(r.submit(f).ok());
        return card.picture(r, kept > 0 && warm_up > 0 ? "town_trail" : nullptr, warm_up);
    };
    with_trail(1, 0.8f);
    const core::Image trail = with_trail(1 + 1.0 / 60, 0.8f), none = with_trail(1 + 1.0 / 60, 0);
    CHECK(compare(trail, none).pixels > 3000);
    // at another size the picture kept is a new one, and holds nothing yet
    with_trail(1, 0.8f);
    settings.resolution_scale = 1.5f;
    r.set_settings(settings);
    const core::Image first_large = with_trail(1 + 1.0 / 60, 0.8f, 0), large = with_trail(1 + 1.0 / 60, 0, 0);
    CHECK(compare(first_large, large).pixels == 0);
    settings = {};
    r.set_settings(settings);

    // a showroom: the paint shows a picture made beforehand, as far as the picture's own alpha says and whatever the gloss map does
    const auto room = r.add_picture(16, 16);
    CHECK(room.ok());
    if (!room) return;
    auto showroom = [&](std::uint8_t alpha, bool evenly) {
        std::vector<std::uint8_t> light(16 * 16 * 4, 255);
        for (std::size_t i = 3; i < light.size(); i += 4) light[i] = alpha;
        r.update_picture(*room, light);
        render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.mirror = false, .surroundings = false, .effects = false, .hud = false});
        f.surroundings = *room;
        for (world::InstanceLook &look : f.looks) {
            look.has_paint = true;
            look.paint.gloss_low = look.paint.gloss_high = 0;
            look.paint.reflection_low = look.paint.reflection_high = 0.6f;
            look.paint.reflects_evenly = evenly;
        }
        for (world::Instance &i : f.instances)
            if (i.look == world::kNone && i.flags.has(world::InstanceFlag::car)) i.look = 0;
        CHECK(r.submit(f).ok());
        return card.picture(r, evenly ? alpha == 255 ? "showroom" : nullptr : nullptr);
    };
    const core::Image dull = showroom(255, false), clear = showroom(0, true), polished = showroom(255, true), half = showroom(128, true);
    const Difference light = compare(dull, polished), by_all = compare(clear, polished), by_half = compare(clear, half);
    std::printf("%s: a showroom's light on %zu pixels of paint, at most %d; of a whole picture %d, of half a one %d\n", info.called().c_str(), light.pixels, light.most, by_all.most, by_half.most);
    CHECK(light.pixels > 1000 && light.most > 60);
    CHECK(by_half.most > by_all.most / 4 && by_half.most < by_all.most * 3 / 4);
    r.remove_picture(*room);

    // two players
    submit(1.5, {.players = 2});
    card.picture(r, "two_players");

    // a dent in the nearest car
    submit(1, {.effects = false, .hud = false});
    const core::Image whole = card.picture(r, nullptr);
    std::vector<world::Vertex> vertices = town.car_assets.meshes[0].vertices;
    for (world::Vertex &v : vertices)
        if (v.position.x < -1.5f && v.position.y > 0) v.position.x += 0.6f;
    r.update_dynamic_mesh(loaded.dent, 0, vertices);
    const core::Image dent = card.picture(r, "dent");
    CHECK(compare(whole, dent).pixels > 300);
    // two of them before a picture: the later one is seen, where they lie on each other in part too
    const std::vector<world::Vertex> &flat = town.car_assets.meshes[0].vertices;
    const std::size_t third = flat.size() / 3;
    for (int i = 0; i < 4; ++i) {
        r.update_dynamic_mesh(loaded.dent, 0, i % 2 == 0 ? flat : vertices);
        CHECK(compare(i % 2 == 0 ? whole : dent, card.picture(r, nullptr, 0)).pixels == 0);
        r.update_dynamic_mesh(loaded.dent, static_cast<std::uint32_t>(third), std::span(flat).subspan(third));
        r.update_dynamic_mesh(loaded.dent, 0, std::span(vertices).first(third * 2));
        r.update_dynamic_mesh(loaded.dent, static_cast<std::uint32_t>(third * 2), std::span(vertices).subspan(third * 2));
        CHECK(compare(dent, card.picture(r, nullptr, 0)).pixels == 0);
    }

    // other sizes of the window, and none
    r.resize(0, 0);
    CHECK(r.draw(1) == render::DrawResult::skipped);
    r.resize(641, 363);
    submit(1, {}, 641, 363);
    CHECK(card.picture(r, "town_small").width == 641);

    // things come and go while pictures are drawn
    r.remove_scenery(loaded.scenery);
    r.remove_library(loaded.car_library);
    CHECK(r.draw(1) == render::DrawResult::drawn);
    CHECK(r.draw(1) == render::DrawResult::drawn);
    CHECK(r.times().gpu_ms > 0);
    CHECK(core::logged_errors() == errors);             // the validation layer's complaints are among them
}

// A large cloud of smoke behind and over the cars, parted by a lamp in its middle. round_the_eye: the camera is in it too.
render::Frame in_smoke(const generated::Loaded &loaded, const generated::Town &town, int puffs, bool round_the_eye)
{
    render::Frame f = generated::frame_at(loaded, town, 1, 1920, 1080, {.hud = false});
    render::ParticleBatch cloud = f.particles.front();
    cloud.particles.clear();
    const core::Vec3 eye = f.views.front().current.position, ahead = f.views.front().current.forward;
    for (int i = 0; i < puffs; ++i) {
        render::Particle p;
        auto some = [i](int k) { return static_cast<float>((i * 7919 + k * 104729 + i * i * 31) % 1000) / 1000; };
        p.position = {30 + 6 + some(1) * 16, -5 + some(2) * 10, 0.3f + some(3) * 2.5f};
        if (round_the_eye && i % 3 == 0) p.position = eye + ahead * (1 + some(1) * 5) + core::Vec3{0, some(2) * 3 - 1.5f, some(3) * 2 - 1};
        p.previous_position = p.position;
        const float size = 2 + some(4) * 2.5f;
        p.size = p.previous_size = {size, size};
        p.angle = p.previous_angle = some(5) * 6;
        p.colour = p.previous_colour = {0.9f, 0.9f, 0.95f, 0.16f};        // much fainter ones the picture rounds away one by one, a smaller one does not
        cloud.particles.push_back(p);
    }
    render::ParticleBatch lamp = cloud;
    lamp.soft_depth = 0;
    lamp.blend = render::Blend::add;
    lamp.particles.resize(std::min<std::size_t>(lamp.particles.size(), 1));
    for (render::Particle &p : lamp.particles) p.position = p.previous_position = {44, 1, 1}, p.size = p.previous_size = {1, 1};
    f.particles = {cloud, lamp};
    return f;
}

struct Smoke {                          // two pictures of it against each other
    double changes = 0, off = 0;        // what the smoke changes at all; how far the other picture is from the first
    Difference farther;                 // pixels more than 24 apart
};
Smoke compare_smoke(const core::Image &without, const core::Image &one, const core::Image &other)
{
    Smoke s;
    for (std::size_t i = 0; i < one.rgba.size(); ++i) s.changes += std::abs(int{one.rgba[i]} - int{without.rgba[i]}), s.off += std::abs(int{other.rgba[i]} - int{one.rgba[i]});
    s.farther = compare(one, other, 24);
    return s;
}

// At the picture's size and at a quarter of it: the same but for a little, the cars' edges too, and less work for the card.
void test_small_smoke(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = 1920, .height = 1080, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    Card card(info);
    auto shown = [&](render::Quality quality, const char *name, double &ms) {
        render::RenderSettings s;
        s.particles = quality;
        r.set_settings(s);
        const core::Image p = card.picture(r, name, 6);
        ms = r.times().gpu_ms;
        return p;
    };
    double plain_ms = 0, full_ms = 0, small_ms = 0;
    CHECK(r.submit(in_smoke(loaded, town, 0, false)).ok());
    const core::Image plain = shown(render::Quality::high, nullptr, plain_ms);
    CHECK(r.submit(in_smoke(loaded, town, 250, false)).ok());
    const core::Image full = shown(render::Quality::high, "smoke_full", full_ms), small = shown(render::Quality::medium, "smoke_small", small_ms);
    if (plain.rgba.empty() || full.rgba.empty() || small.rgba.empty()) return;
    const Smoke s = compare_smoke(plain, full, small);
    std::printf("%s: smoke at a quarter: off by %.1f %% of what the smoke changes, %zu pixels by more than 24, at most %d; the card %.2f ms without it, %.2f in full, %.2f small\n",
                info.called().c_str(), s.off / s.changes * 100, s.farther.pixels, s.farther.most, plain_ms, full_ms, small_ms);
    CHECK(s.changes > 1e6 && s.off < s.changes * 0.06);
    CHECK(s.farther.pixels < 4000);
    CHECK(core::logged_errors() == errors);
}

// The picture is drawn larger than the window: smoke with soft edges is drawn at the window's size and looks the same there. Where the
// picture is no larger than the window nothing of that is done. In the picture itself each puff is rounded to 8 bits, 4 % of what this smoke
// changes; the smaller ones round nothing, so the one at a quarter tells how right the one of the window's size is.
void test_smoke_of_the_windows_size(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = 1920, .height = 1080, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    Card card(info);
    render::FrameTimes times;
    auto shown = [&](float scale, bool smaller, const char *name, render::Quality quality = render::Quality::high) {
        render::diagnostics().small_smoke = smaller;
        render::RenderSettings s;
        s.resolution_scale = scale;
        s.particles = quality;
        r.set_settings(s);
        const core::Image p = card.picture(r, name, 6);
        times = r.times();
        render::diagnostics() = {};
        return p;
    };
    for (const float scale : {1.0f, 1.4f, 2.0f}) {
        CHECK(r.submit(in_smoke(loaded, town, 0, true)).ok());
        const core::Image plain = shown(scale, true, nullptr);
        CHECK(r.submit(in_smoke(loaded, town, 300, true)).ok());
        const std::string number = std::to_string(static_cast<int>(scale * 100 + 0.5f));
        const core::Image full = shown(scale, false, scale == 2 ? "smoke_window_full" : nullptr);
        const render::FrameTimes all = times;
        const core::Image quarter = shown(scale, true, nullptr, render::Quality::medium);
        const core::Image small = shown(scale, true, scale == 2 ? "smoke_window_small" : nullptr);
        if (plain.rgba.empty() || full.rgba.empty() || quarter.rgba.empty() || small.rgba.empty()) return;
        const Smoke s = compare_smoke(plain, full, small), fine = compare_smoke(plain, small, quarter);
        std::printf("%s: at %s %% smoke over %.1f screens, %.1f of them at the window's size: off by %.1f %% of what the smoke changes, %.1f %% from a quarter, %zu pixels by more than 24, at most %d; the card %.2f ms, %.2f in full\n",
                    info.called().c_str(), number.c_str(), times.smoke, times.smoke_smaller, s.off / s.changes * 100, fine.off / fine.changes * 100, s.farther.pixels, s.farther.most, times.gpu_ms, all.gpu_ms);
        CHECK(s.changes > 1e6);
        CHECK(all.smoke > 10 && all.smoke_smaller == 0 && core::testing::near(static_cast<float>(times.smoke), static_cast<float>(all.smoke), 0.01f));
        if (scale == 1) {
            CHECK(times.smoke_smaller == 0 && s.off == 0);
            continue;
        }
        CHECK(times.smoke_smaller > times.smoke * 0.8);
        CHECK(s.off > 0 && s.off < s.changes * 0.06);
        CHECK(fine.off < fine.changes * 0.01);
        CHECK(s.farther.pixels < 200);
    }
    CHECK(core::logged_errors() == errors);
}

// Things whose vertices carry their light look the same whatever lamps there are; things that stand higher in a car's surroundings change
// what the paint shows and nothing else, whoever culls.
void test_own_light_and_height(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    for (const bool own : {false, true}) {
        auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
        CHECK(made.ok());
        if (!made) return;
        render::Renderer &r = **made;
        generated::Town other = town;
        for (world::AssetLibrary *a : {&other.scenery_assets, &other.car_assets})
            for (world::Material &m : a->materials) m.light.in_vertices = own;
        generated::Loaded loaded;
        CHECK(generated::load(r, other, loaded));
        render::Frame f = generated::frame_at(loaded, other, 1, kWidth, kHeight, {.effects = false, .hud = false});
        CHECK(r.submit(f).ok());
        const core::Image lit = card.picture(r, own ? "own_light" : nullptr);
        for (world::LightRig &rig : f.light_rigs) {
            for (auto &l : rig.lights) l.colour = l.colour * 0.3f;
            rig.ambient = rig.ambient * 0.3f;           // the road's shine goes by the sun's place, not by its colour
        }
        CHECK(r.submit(f).ok());
        const std::size_t changed = compare(lit, card.picture(r, nullptr)).pixels;
        CHECK(own ? changed == 0 : changed > 5000);
        const core::Image in_sun = card.picture(r, nullptr);
        for (world::LightRig &rig : f.light_rigs) rig.sunlight = 0;                 // for the shadows: the shine does not go by it
        CHECK(r.submit(f).ok());
        CHECK(compare(in_sun, card.picture(r, nullptr)).pixels == 0);
        if (own) continue;

        for (world::Instance &i : other.scenery) i.flags.set(world::InstanceFlag::raised_in_reflection);
        const auto higher = r.add_scenery(loaded.scenery_library, other.scenery);
        CHECK(higher.ok());
        if (!higher) return;
        auto both = [&](bool surroundings, render::CullOn on) {
            render::diagnostics().cull_on = on;
            std::array<core::Image, 2> out;
            for (std::size_t k = 0; k < 2; ++k) {
                loaded.scenery = k == 0 ? loaded.scenery : *higher;
                CHECK(r.submit(generated::frame_at(loaded, other, 1, kWidth, kHeight, {.surroundings = surroundings, .effects = false, .hud = false})).ok());
                out[k] = card.picture(r, nullptr, 8);
            }
            return out;
        };
        const render::SceneryId low = loaded.scenery;
        const auto by_card = both(true, render::CullOn::card);
        loaded.scenery = low;
        const auto by_processor = both(true, render::CullOn::processor);
        loaded.scenery = low;
        const auto without = both(false, render::CullOn::card);
        render::diagnostics() = {};
        CHECK(compare(by_card[0], by_card[1]).pixels > 200 && compare(by_card[1], by_processor[1]).pixels == 0 && compare(without[0], without[1]).pixels == 0);
    }
    CHECK(core::logged_errors() == errors);
}

// A driver that takes no notice of how many draws the card has counted, and draws the whole of every list: nothing changes, whatever the
// lists of the pictures before were. The same for a card told never to count.
void test_misread_counts(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    if (info.api != render::CardApi::vulkan) return;
    const int errors = core::logged_errors();
    Card card(info);
    std::array<std::vector<core::Image>, 3> seen;       // read as it is, misread, never counted
    for (const bool counts : {true, false}) {
        render::diagnostics() = {.cull_on = render::CullOn::card, .misread_counts = counts};
        auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true, .counts_draws = counts});
        CHECK(made.ok());
        generated::Loaded loaded;
        if (!made || !CHECK(generated::load(**made, town, loaded))) break;
        for (const double seconds : {1.0, 2.0, 3.6, 1.0}) {
            for (const bool misread : {true, false}) {
                if (misread && !counts) continue;
                render::diagnostics().misread_counts = misread;
                CHECK((*made)->submit(generated::frame_at(loaded, town, seconds, kWidth, kHeight, {})).ok());
                seen[!counts ? 2 : misread ? 1 : 0].push_back(card.picture(**made, nullptr));
            }
        }
    }
    render::diagnostics() = {};
    CHECK(seen[0].size() == 4 && seen[1].size() == 4 && seen[2].size() == 4);
    for (std::size_t i = 0; i < std::min(seen[1].size(), seen[2].size()); ++i) CHECK(compare(seen[0][i], seen[1][i], 0).pixels == 0 && compare(seen[0][i], seen[2][i], 0).pixels == 0);
    CHECK(core::logged_errors() == errors);
}

// A flag's cloth moves in every picture; as the original has it, it goes from page to page.
void test_cloth(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Town other = town;       // nothing else goes by the scene's clock
    for (world::Material &m : other.scenery_assets.materials) m.scroll = {}, m.pictures.clear();
    for (world::Model &m : other.scenery_assets.models) m.motion = {};
    generated::Loaded loaded;
    CHECK(generated::load(r, other, loaded));
    render::Frame f = generated::frame_at(loaded, other, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .person = false});
    const auto at = [&](double pages, double animation_step, const char *name = nullptr) {
        f.scene_seconds = 1 + pages / 8;                // 8 pages a second
        f.previous_scene_seconds = f.scene_seconds - 1.0 / 60;
        f.animation_step = animation_step;
        CHECK(r.submit(f).ok());
        return card.picture(r, name);
    };
    const core::Image page = at(0, 0), next = at(1, 0), first_way = at(0.25, 0), half_way = at(0.5, 0, "cloth");
    const std::size_t whole = compare(page, next).pixels;
    CHECK(whole > 200);
    CHECK(compare(page, first_way).pixels > whole / 10 && compare(first_way, half_way).pixels > whole / 10 && compare(half_way, next).pixels > whole / 10);
    CHECK(compare(page, first_way).pixels < whole && compare(half_way, next).pixels < whole);
    constexpr double kOriginal = 1.0 / 30;
    const core::Image page_then = at(0, kOriginal);
    CHECK(compare(page, page_then, 3).pixels == 0 && compare(next, at(1, kOriginal), 3).pixels == 0);
    CHECK(compare(page_then, at(0.5, kOriginal)).pixels == 0);
    // also in a picture between two steps of the world
    const auto half_a_step_on = [&](double pages_before, double pages) {
        at(pages, 0);
        f.previous_scene_seconds = 1 + pages_before / 8;
        CHECK(r.submit(f).ok());
        CHECK(r.draw(0.5f) == render::DrawResult::drawn);
        auto p = r.read_picture();
        CHECK(p.ok());
        return p ? std::move(*p) : core::Image{};
    };
    const core::Image due = half_a_step_on(0.4375, 0.4375), between = half_a_step_on(0.375, 0.5), after = half_a_step_on(0.5, 0.5);
    CHECK(compare(due, between, 0).pixels == 0 && compare(after, between).pixels > 200);

    // each flag has a start of its own: all of them a page ahead are as the ones of a page later, and every second one ahead is neither
    std::uint32_t flag = 0;
    while (flag < other.scenery_assets.models.size() && other.scenery_assets.models[flag].flip_book.meshes.empty()) ++flag;
    std::vector<world::Instance> ahead = other.scenery, mixed = other.scenery;
    int number = 0;
    for (std::size_t i = 0; i < ahead.size(); ++i)
        if (ahead[i].model.index == flag) ahead[i].ahead_seconds = 1.0f / 8, mixed[i].ahead_seconds = ++number % 2 ? 1.0f / 8 : 0;
    const auto all_ahead = r.add_scenery(loaded.scenery_library, ahead), some_ahead = r.add_scenery(loaded.scenery_library, mixed);
    CHECK(all_ahead.ok() && some_ahead.ok());
    if (!all_ahead || !some_ahead) return;
    for (const double way : {0.0, kOriginal}) {
        const auto of = [&](render::SceneryId scenery, double pages) { return f.scenery = scenery, at(pages, way); };
        const core::Image now = of(loaded.scenery, 0), later = of(loaded.scenery, 1), all = of(*all_ahead, 0), some = of(*some_ahead, 0);
        CHECK(compare(all, later, 3).pixels == 0 && compare(some, now).pixels > 100 && compare(some, later).pixels > 100);
    }
    CHECK(core::logged_errors() == errors);
}

// Pictures that slide over their surface (water, clouds) do so in every step of the world, also where flags and wheels go as the original has them.
void test_slides(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    const auto changed = [&](bool slides) {             // by one step of the world
        generated::Town other = town;
        for (world::Material &m : other.scenery_assets.materials) m.pictures.clear(), m.scroll = slides ? m.scroll : world::TextureScroll{};
        for (world::Model &m : other.scenery_assets.models) m.motion = {};
        generated::Loaded loaded;
        CHECK(generated::load(r, other, loaded));
        render::Frame f = generated::frame_at(loaded, other, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .person = false});
        f.animation_step = 1.0 / 30;
        const auto at = [&](double step) {
            f.scene_seconds = f.previous_scene_seconds = 1 + step / 60;
            CHECK(r.submit(f).ok());
            return card.picture(r, nullptr);
        };
        const core::Image first = at(0.1), second = at(1.1), third = at(2.1);
        return std::pair{compare(first, second, 0).pixels, compare(second, third, 0).pixels};
    };
    const auto sliding = changed(true), still = changed(false);
    std::printf("%s: what slides changes %zu and %zu pixels from step to step, without it %zu and %zu\n", info.called().c_str(), sliding.first, sliding.second, still.first, still.second);
    CHECK(still.first == 0 && still.second == 0 && sliding.first > 200 && sliding.second > 200);
    CHECK(core::logged_errors() == errors);
}

// Two players: the paint of each one's view shows the surroundings of a car of its own, and no farther than they reach.
void test_surroundings_of_two(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    render::RenderSettings settings;
    settings.ambient_occlusion = render::Quality::off, settings.antialiasing = render::Antialiasing::off;
    settings.reflections = render::Quality::high;
    r.set_settings(settings);
    render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.mirror = false, .effects = false, .hud = false, .fog = false, .players = 2});
    f.effects.chrome = 1;
    std::vector<render::View> faces;
    for (const render::View &v : f.views)
        if (v.kind == render::ViewKind::reflection_face) faces.push_back(v), faces.back().player = 1;
    CHECK(faces.size() == 6);
    f.views.insert(f.views.begin(), faces.begin(), faces.end());
    const auto shown = [&](auto change, const char *name = nullptr) {               // by the faces of the player asked for
        render::Frame other = f;
        for (render::View &v : other.views)
            if (v.kind == render::ViewKind::reflection_face) change(v);
        CHECK(r.submit(other).ok());
        return card.picture(r, name);
    };
    const auto halves = [&](const core::Image &a, const core::Image &b) {
        std::array<std::size_t, 2> out{};
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) out[y >= kHeight / 2] += !(colour_at(a, x, y) == colour_at(b, x, y));
        return out;
    };
    const core::Image whole = shown([](render::View &) {}, "surroundings_of_two");
    for (const std::uint8_t player : {std::uint8_t{0}, std::uint8_t{1}}) {
        const auto none = halves(whole, shown([&](render::View &v) { if (v.player == player) v.scenery.clear(); }));
        const auto near = halves(whole, shown([&](render::View &v) { if (v.player == player) v.farthest = 32; }));
        const auto far = halves(whole, shown([&](render::View &v) { if (v.player == player) v.farthest = 5000; }));
        std::printf("%s: player %d without surroundings: %zu and %zu pixels, with those of 32 metres %zu and %zu\n", info.called().c_str(), player + 1, none[0], none[1], near[0], near[1]);
        CHECK(none[player] > 1000 && none[1 - player] == 0 && near[player] > 100 && near[player] <= none[player] && near[1 - player] == 0);
        CHECK(far[0] == 0 && far[1] == 0);
    }
    CHECK(core::logged_errors() == errors);
}

// The mirror's cars reflect what is round them though no other view has a car; and of two players the one whose view has just changed is
// at the step's end at once, while the other goes on evenly.
void test_views_apart(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    render::RenderSettings settings;
    settings.reflections = render::Quality::high;
    r.set_settings(settings);
    const auto alone = [&](bool surroundings) {
        render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.surroundings = surroundings, .effects = false});
        f.effects.chrome = 1;
        for (render::View &v : f.views)
            if (v.kind == render::ViewKind::main) std::erase_if(v.instances, [&](const render::VisibleInstance &i) { return f.instances[i.index].flags.has(world::InstanceFlag::car); });
        CHECK(r.submit(f).ok());
        return card.picture(r, surroundings ? "mirror_alone" : nullptr);
    };
    const core::Image nothing_round = alone(false);     // before there ever was anything
    const core::Image in_mirror = alone(true);
    const Difference reflected = compare(nothing_round, in_mirror);
    std::printf("%s: %zu pixels of the mirror's cars reflect, at most %d\n", info.called().c_str(), reflected.pixels, reflected.most);
    CHECK(reflected.pixels > 20);

    render::Frame two = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.mirror = false, .surroundings = false, .effects = false, .hud = false, .players = 2});
    const auto at = [&](float fraction, bool cut) {
        for (render::View &v : two.views)
            if (v.kind == render::ViewKind::player_two) v.cut = cut;
        CHECK(r.submit(two).ok());
        CHECK(r.draw(fraction) == render::DrawResult::drawn);
        auto p = r.read_picture();
        CHECK(p.ok());
        return p ? std::move(*p) : core::Image{};
    };
    const core::Image half = at(0.5f, false), whole = at(1, false), cut = at(0.5f, true);
    std::size_t first_moved = 0, first_wrong = 0;
    for (int y = 0; y < kHeight / 2; ++y)
        for (int x = 0; x < kWidth; ++x) first_moved += !(colour_at(half, x, y) == colour_at(whole, x, y)), first_wrong += !(colour_at(half, x, y) == colour_at(cut, x, y));
    CHECK(first_moved > 1000 && first_wrong == 0);
    CHECK(core::logged_errors() == errors);
}

// A roof that is a level mirror shows what a camera at the car would see of the scenery, looking up as the player's looks down: the right
// way round, at the right place, without ripples, and three quarters as bright, times the light on the car. Most of it lies almost straight
// ahead, seen from behind the car.
void test_mirror_roof(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    constexpr float kReflected = 0.75f;                 // 96 of 128, in the game
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Town other = town;
    for (world::Vertex &v : other.car_assets.meshes[0].vertices) v.normal = {0, 0, 1};
    generated::Loaded loaded;
    CHECK(generated::load(r, other, loaded));
    render::RenderSettings settings;
    settings.ambient_occlusion = render::Quality::off;
    settings.antialiasing = render::Antialiasing::off;
    auto shown = [&](render::Quality quality, const char *name, float light = 1) {
        settings.reflections = quality;
        r.set_settings(settings);
        render::Frame f = generated::frame_at(loaded, other, 1, kWidth, kHeight, {.mirror = false, .effects = false, .hud = false, .fog = false});
        f.effects.chrome = 1;
        for (world::LightRig &rig : f.light_rigs) {
            rig.ambient = {light, light, light};
            for (world::LightRig::Light &l : rig.lights) l.colour = {};
        }
        CHECK(r.submit(f).ok());
        return card.picture(r, name, 8);
    };
    const core::Image none = shown(render::Quality::off, nullptr), low = shown(render::Quality::low, "mirror_roof_low"), high = shown(render::Quality::high, "mirror_roof_high");
    const core::Image dim = shown(render::Quality::high, "mirror_roof_dim", 0.5f);

    render::Frame f = generated::frame_at(loaded, other, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false});
    const render::Frame cars = generated::frame_at(loaded, other, 1, kWidth, kHeight, {.mirror = false, .effects = false, .hud = false, .fog = false});
    for (render::View &v : f.views) {
        v.current.position = cars.views.front().current.position;       // of the faces
        v.current.forward.z = -v.current.forward.z;
        v.previous = v.current;
    }
    CHECK(cars.views.front().kind == render::ViewKind::reflection_face && r.submit(f).ok());
    const core::Image wanted = card.picture(r, "mirror_roof_wanted");   // upside down
    if (none.rgba.empty() || low.rgba.empty() || high.rgba.empty() || wanted.rgba.empty()) return;
    std::size_t roof = 0, right_low = 0, right_high = 0, bright = 0, halved = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            if (const core::Vec3 c = colour_at(none, x, y); c.x + c.y + c.z > 0) continue;              // a mirror of nothing is black
            const core::Vec3 to = colour_at(wanted, x, kHeight - 1 - y) * kReflected;
            auto right = [&](const core::Image &p) { const core::Vec3 d = colour_at(p, x, y) - to; return std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)}) <= 4; };
            ++roof, right_low += right(low), right_high += right(high);
            const core::Vec3 whole = colour_at(high, x, y);
            if (whole.x > 60) ++bright, halved += std::abs(colour_at(dim, x, y).x - whole.x / 2) <= 2;
        }
    std::printf("%s: a roof like a mirror, %zu pixels: %zu right on High, %zu on Low\n", info.called().c_str(), roof, right_high, right_low);
    CHECK(roof > 20000 && right_high > roof * 11 / 20 && right_low > roof * 3 / 10);         // the rest: a house's windows, too small for the faces
    std::printf("%s: in half the light %zu of %zu bright pixels of it are half as bright\n", info.called().c_str(), halved, bright);
    CHECK(bright > 5000 && halved > bright * 98 / 100);
    CHECK(core::logged_errors() == errors);
}

// A quad is there as far as its mask is: one that covers, one that is added, and the mirror's picture, which the game's mirror is cut out of.
void test_masked_quads(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    world::AssetLibrary own;
    own.name = "masks";
    world::Texture mask;                                // black; its right half is there
    mask.name = "half", mask.width = 64, mask.height = 32, mask.levels = 1;
    mask.alpha = world::AlphaKind::cut;
    mask.wrap_u = mask.wrap_v = world::Wrap::clamp;
    for (int i = 0; i < 64 * 32; ++i) mask.rgba.insert(mask.rgba.end(), {0, 0, 0, static_cast<std::uint8_t>(i % 64 < 32 ? 0 : 255)});
    own.textures.push_back(std::move(mask));
    const auto library = r.add_library(own);
    CHECK(library.ok());
    if (!library) return;

    render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.effects = false, .hud = false});
    auto quad = [&](render::Rect at, core::Vec4 colour, world::TextureRef texture = {}) -> render::Quad & {
        render::Quad &q = f.quads.emplace_back();
        q.current = {render::QuadCorner{at.low, {0, 0}, colour}, render::QuadCorner{{at.high.x, at.low.y}, {1, 0}, colour}, render::QuadCorner{{at.low.x, at.high.y}, {0, 1}, colour},
                     render::QuadCorner{at.high, {1, 1}, colour}};
        q.previous = q.current;
        q.texture = texture;
        return q;
    };
    auto masked = [&](render::Quad &q, render::Rect at) { q.mask = {*library, world::TextureId{0}}, q.mask_place = at; };
    quad({{0, 0}, {kWidth, kHeight}}, {0, 0, 1, 1});
    masked(quad({{100, 100}, {500, 300}}, {1, 0, 0, 1}), {{200, 50}, {600, 350}});                       // from 400 on
    render::Quad &added = quad({{100, 400}, {500, 600}}, {0, 1, 0, 1});
    added.blend = render::Blend::add;
    masked(added, {{600, 400}, {200, 600}});                                                             // turned round: up to 400
    masked(quad({{700, 100}, {1100, 200}}, {1, 1, 1, 1000}, r.view_picture(render::ViewKind::mirror)), {{700, 100}, {1100, 200}});
    quad({{700, 400}, {1100, 500}}, {1, 1, 1, 1000}, r.view_picture(render::ViewKind::mirror));          // the same without a mask
    CHECK(r.submit(f).ok());
    const core::Image p = card.picture(r, "masked_quads");
    if (p.rgba.empty()) return;
    auto wrong = [&](int x0, int y0, int x1, int y1, auto wanted) {
        std::size_t n = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const core::Vec3 d = colour_at(p, x, y) - wanted(x, y);
                n += std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)}) > 1;
            }
        return n;
    };
    auto plain = [](core::Vec3 c) { return [c](int, int) { return c; }; };
    // eight pixels off the mask's own soft edge
    const std::size_t covers = wrong(100, 100, 392, 300, plain({0, 0, 255})) + wrong(408, 100, 500, 300, plain({255, 0, 0}));
    const std::size_t adds = wrong(100, 400, 392, 600, plain({0, 255, 255})) + wrong(408, 400, 500, 600, plain({0, 0, 255}));
    const std::size_t mirror = wrong(700, 100, 892, 200, plain({0, 0, 255})) + wrong(908, 100, 1100, 200, [&](int x, int y) { return colour_at(p, x, y + 300); });
    const std::size_t shown = wrong(700, 400, 1100, 500, plain({0, 0, 255}));
    std::printf("%s: quads with a mask, wrong pixels: %zu covering, %zu added, %zu of the mirror's picture\n", info.called().c_str(), covers, adds, mirror);
    CHECK(covers == 0 && adds == 0 && mirror == 0 && shown > 30000);
    CHECK(core::logged_errors() == errors);
}

// Near the sun's mirror image the reflection on glossy paint is stronger than the picture it shows, up to twice.
void test_strong_gloss(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    auto shown = [&](float strength, const char *name) {
        auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
        CHECK(made.ok());
        if (!made) return core::Image{};
        generated::Town other = town;
        for (world::Material &m : other.car_assets.materials) {
            if (!m.gloss_in_alpha) continue;
            m.light.specular = {};
            m.light.gloss_power = 0, m.light.gloss_strength = strength;             // the same whatever the direction
            m.light.gloss_low = 0, m.light.gloss_high = 0.5f;
        }
        generated::Loaded loaded;
        CHECK(generated::load(**made, other, loaded));
        CHECK((*made)->submit(generated::frame_at(loaded, other, 1, kWidth, kHeight, {.effects = false, .hud = false})).ok());
        return card.picture(**made, name, 8);
    };
    const core::Image whole = shown(2, "gloss_1"), twice = shown(4, "gloss_2"), more = shown(6, nullptr);
    if (whole.rgba.empty() || twice.rgba.empty() || more.rgba.empty()) return;
    std::size_t brighter = 0, darker = 0;
    for (std::size_t i = 0; i < whole.rgba.size(); ++i) brighter += twice.rgba[i] > whole.rgba[i] + 2, darker += twice.rgba[i] + 2 < whole.rgba[i];
    std::printf("%s: a gloss of 2 against 1: %zu numbers brighter, %zu darker\n", info.called().c_str(), brighter, darker);
    CHECK(brighter > 1000 && darker < brighter / 50);
    CHECK(compare(twice, more).pixels == 0);
    CHECK(core::logged_errors() == errors);
}

// What lies on a surface shows though it is a little below it, by its own layer or by the view's least one; what is under the floor does
// not stand out of it; the sun's own disc is hidden by what stands before it.
// What a car's shadow falls on, how far it goes, what of a car casts it, and which views decide.
void test_shadows(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    using core::Vec3;
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    render::RenderSettings with, without;
    with.antialiasing = render::Antialiasing::off, with.ambient_occlusion = with.reflections = render::Quality::off;
    without = with, without.shadows = render::Quality::off;

    constexpr std::uint64_t kFirst = 11, kSecond = 12;                                  // owners: the cars 8 and 17 metres ahead
    const auto of = [](const render::Frame &f, std::uint64_t owner) { return *std::find_if(f.shadows.begin(), f.shadows.end(), [&](const render::Shadow &s) { return s.owner == owner; }); };
    const auto is_of = [](const render::Frame &f, std::uint64_t owner) { return [&f, owner](const render::VisibleInstance &v) { return f.instances[v.index].owner == owner; }; };
    const auto main_of = [](render::Frame &f) -> render::View & { return *std::find_if(f.views.begin(), f.views.end(), [](const render::View &v) { return v.kind == render::ViewKind::main; }); };
    const auto look = [&](render::Frame &f, Vec3 from, Vec3 to) {
        render::View &v = main_of(f);
        v.current.position = from, v.current.forward = core::normalize(to - from), v.previous = v.current;
    };
    // the frame with one car's shadow, away from `light` metres off its middle
    const auto one = [&](std::uint64_t owner, Vec3 light, float reach, generated::Choice choice = {.mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false}) {
        render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, choice);
        render::Shadow s = of(f, owner);
        s.light = s.current.origin + light, s.reach = reach;
        f.shadows = {s};
        return f;
    };
    struct Taken {
        core::Image lit, shaded;
        std::size_t darker(int top = 0, int bottom = kHeight) const
        {
            std::size_t n = 0;
            for (int y = top; y < bottom; ++y)
                for (int x = 0; x < kWidth; ++x) n += by(x, y) > 12;
            return n;
        }
        float by(int x, int y) const { const Vec3 d = colour_at(lit, x, y) - colour_at(shaded, x, y); return d.x + d.y + d.z; }
        float darkest() const                           // what is left of the light where the least is
        {
            float least = 1;
            for (int y = 0; y < kHeight; ++y)
                for (int x = 0; x < kWidth; ++x)
                    if (const float was = colour_at(lit, x, y).y; was > 45) least = std::min(least, colour_at(shaded, x, y).y / was);
            return least;
        }
    };
    const auto take = [&](const render::Frame &f, const char *name = nullptr) {
        Taken t;
        CHECK(r.submit(f).ok());
        r.set_settings(without);
        t.lit = card.picture(r, nullptr);
        r.set_settings(with);
        t.shaded = card.picture(r, name);
        return t;
    };
    // pixels of what `f` shows and `less` does not, darkened by a shadow
    const auto darker_on = [&](const Taken &t, const render::Frame &less, std::size_t &all) {
        CHECK(r.submit(less).ok());
        r.set_settings(without);
        const core::Image bare = card.picture(r, nullptr);
        std::size_t n = 0;
        all = 0;
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) {
                const Vec3 d = colour_at(t.lit, x, y) - colour_at(bare, x, y);
                if (std::abs(d.x) + std::abs(d.y) + std::abs(d.z) <= 6) continue;
                ++all;
                n += t.by(x, y) > 6;
            }
        return n;
    };

    // The lowest quality reads the soft edge at half the places: the same outline, not the same picture
    {
        const render::Frame f = one(kFirst, {20, 30, 100}, 12);
        CHECK(r.submit(f).ok());
        r.set_settings(without);
        const core::Image lit = card.picture(r, nullptr);
        core::Image by[2];
        for (const int low : {0, 1}) {
            render::RenderSettings s = with;
            s.shadows = low ? render::Quality::low : render::Quality::medium;
            r.set_settings(s);
            by[low] = card.picture(r, nullptr);
        }
        std::size_t shaded = 0, differ = 0;
        float most = 0;
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) {
                const Vec3 d = colour_at(by[0], x, y) - colour_at(by[1], x, y), dark = colour_at(lit, x, y) - colour_at(by[0], x, y);
                const float off = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
                shaded += dark.x + dark.y + dark.z > 12, differ += off > 0, most = std::max(most, off);
            }
        std::printf("%s: a shadow of low quality: %zu of %zu pixels are others, by %.0f of 255 at most\n", info.called().c_str(), differ, shaded, static_cast<double>(most));
        CHECK(shaded > 1000 && differ > 0 && differ * 6 < shaded && most < 20);               // of an outline half as fine: a fifth of them, by 26
    }
    // a low light behind the second car: its shadow goes over the first one and lies on the road alone
    {
        render::Frame f = one(kSecond, {}, 60);
        const Vec3 a = of(generated::frame_at(loaded, town, 1, kWidth, kHeight), kFirst).current.origin, b = f.shadows[0].current.origin;
        const Vec3 away = core::normalize(b - a);
        f.shadows[0].light = b + Vec3{away.x, away.y, 0.08f} * 200.0f;
        look(f, {a.x + 6, a.y - 6, 2}, a);
        const Taken t = take(f, "shadow_on_no_car");
        render::Frame less = f;
        std::erase_if(main_of(less).instances, is_of(less, kFirst));
        std::size_t car = 0;
        const std::size_t on_car = darker_on(t, less, car);
        std::printf("%s: a shadow over a car: %zu pixels of the road, %zu of the car's %zu\n", info.called().c_str(), t.darker(), on_car, car);
        CHECK(car > 5000 && on_car == 0 && t.darker() > 1000);
    }
    // it ends at its reach: a car lifted over the road
    for (const float up : {3.0f, 11.0f}) {
        render::Frame f = one(kFirst, {0, 0, 300}, 10);
        for (world::Instance &i : f.instances)
            if (i.owner == kFirst) i.previous.origin.z += up, i.current.origin.z += up;
        f.shadows[0].previous.origin.z += up, f.shadows[0].current.origin.z += up;
        const std::size_t darker = take(f, up < 5 ? "shadow_of_a_lifted_car" : nullptr).darker();
        std::printf("%s: under a car lifted by %.0f metres %zu pixels are darker\n", info.called().c_str(), static_cast<double>(up), darker);
        CHECK(up < 5 ? darker > 1000 : darker == 0);
    }
    // what faces away from the light loses none of it: a thing behind the car, seen from its dark side
    {
        render::Frame f = one(kFirst, {-200, 0, 20}, 40);
        const Vec3 a = f.shadows[0].current.origin;
        std::uint32_t thing = world::kNone;
        for (std::uint32_t i = 0; i < f.instances.size(); ++i)
            if (f.instances[i].owner == kSecond && thing == world::kNone) thing = i;
        world::Instance &i = f.instances[thing];
        i.flags = {};
        i.current.origin = a + Vec3{5.5f, 0, 0}, i.previous = i.current;
        render::View &v = main_of(f);
        std::erase_if(v.instances, [&](const render::VisibleInstance &s) { return s.index != thing && f.instances[s.index].owner == kSecond; });
        look(f, a + Vec3{13, 1, 1.5f}, a);
        const Taken t = take(f, "shadow_on_no_dark_side");
        render::Frame less = f;
        std::erase_if(main_of(less).instances, [&](const render::VisibleInstance &s) { return s.index == thing; });
        std::size_t all = 0;
        const std::size_t on_it = darker_on(t, less, all);
        std::printf("%s: a shadow over a thing's dark side: %zu of its %zu pixels, %zu in all\n", info.called().c_str(), on_it, all, t.darker());
        CHECK(all > 5000 && on_it < all / 20 && t.darker() > 500);
    }
    // the body's shadow is as dark as was asked for, the windows' fainter; together they are no darker than the body
    float left[3] = {};
    for (int k = 0; k < 3; ++k) {
        render::Frame f = one(kFirst, {0, -200, 140}, 10);
        for (world::Instance &i : f.instances)
            if (i.owner == kFirst) i.flags.set(world::InstanceFlag::casts_shadow, k == 2 ? i.model.index <= 1 : i.model.index == static_cast<std::uint32_t>(k));       // 0: the body, 1: the windows
        left[k] = take(f, k == 1 ? "shadow_of_glass" : nullptr).darkest();
    }
    std::printf("%s: of the light a body leaves %.2f, windows %.2f, both %.2f\n", info.called().c_str(), static_cast<double>(left[0]), static_cast<double>(left[1]), static_cast<double>(left[2]));
    CHECK(std::abs(left[0] - 0.5f) < 0.03f && std::abs(left[1] - 0.7f) < 0.03f && std::abs(left[2] - left[0]) < 0.02f);
    // light comes through holes: a body whose rear half is one
    std::size_t darker[2] = {};
    for (const bool hole : {false, true}) {
        generated::Town other = town;
        world::Mesh &m = other.car_assets.meshes[0];
        world::Material &paint = other.car_assets.materials[m.submeshes[0].material.index];
        paint.texture = {}, paint.slot = world::TextureSlot::none, paint.gloss_in_alpha = false, paint.alpha_cut = 0.5f;
        for (world::Vertex &v : m.vertices) v.colour.w = hole && v.position.x < 0 ? 0.0f : 1.0f;
        const auto library = r.add_library(other.car_assets);
        CHECK(library.ok());
        if (!library) return;
        render::Frame f = one(kFirst, {0, -200, 140}, 10);
        for (world::Instance &i : f.instances) {
            if (i.owner != kFirst) continue;
            i.flags.set(world::InstanceFlag::casts_shadow, i.model.index == 0);
            if (i.model.index == 0) i.library = *library, i.dynamic_mesh = {};
        }
        look(f, of(f, kFirst).current.origin + Vec3{0, 12, 6}, of(f, kFirst).current.origin);
        darker[hole] = take(f, hole ? "shadow_with_a_hole" : nullptr).darker();
        r.remove_library(*library);
    }
    std::printf("%s: a body darkens %zu pixels, one with its half cut away %zu\n", info.called().c_str(), darker[0], darker[1]);
    CHECK(darker[0] > 3000 && darker[1] > darker[0] * 3 / 10 && darker[1] < darker[0] * 7 / 10);

    // the second player's view and the mirror have their lamps' shadows though the first player looks at the sky
    for (const bool mirror : {false, true}) {
        render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight,
                                              {.mirror = mirror, .surroundings = false, .effects = false, .hud = mirror, .fog = false, .person = false, .lamps = true, .players = mirror ? 1 : 2});
        render::View &v = main_of(f);
        v.current.forward = {0, 0, 1}, v.current.up = {-1, 0, 0}, v.previous = v.current;
        const Taken t = take(f, mirror ? "shadows_in_the_mirror" : "shadows_of_player_two");
        const std::size_t there = mirror ? t.darker(0, kHeight / 8) : t.darker(kHeight / 2, kHeight);
        std::printf("%s: lamps' shadows in %s alone: %zu pixels\n", info.called().c_str(), mirror ? "the mirror" : "the second player's view", there);
        CHECK(there > (mirror ? 30u : 1000u));               // the mirror is small, and the car far off in it
    }
    // a car has other parts in a view that shows it smaller: they cast nothing where it is seen large
    {
        render::Frame f = one(kFirst, {0, -200, 140}, 10, {.surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
        CHECK(r.submit(f).ok());
        r.set_settings(with);
        const core::Image alone = card.picture(r, nullptr);
        world::Instance other = *std::find_if(f.instances.begin(), f.instances.end(), [](const world::Instance &i) { return i.owner == kFirst; });
        other.id = 5000, other.current.origin += Vec3{0, 0, 1.2f}, other.previous.origin += Vec3{0, 0, 1.2f};
        f.instances.push_back(other);
        for (render::View &v : f.views)
            if (v.kind == render::ViewKind::mirror) v.instances.push_back({static_cast<std::uint32_t>(f.instances.size() - 1), 0});
        CHECK(r.submit(f).ok());
        CHECK(compare(alone, card.picture(r, nullptr)).pixels == 0);
    }
    CHECK(core::logged_errors() == errors);
}

// A side mirror shades the car it hangs on and nothing else, at the shadows' highest quality alone, and never what is inside a car. Of two
// players' views only the one that shows the mirror has its shadow.
void test_side_mirrors(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    using core::Vec3;
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    constexpr std::uint64_t kFirst = 11;
    constexpr std::uint32_t kBody = 0, kWheel = 2;                                      // the scene's models; the wheel stands for a mirror
    render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
    render::Shadow s = *std::find_if(f.shadows.begin(), f.shadows.end(), [](const render::Shadow &of) { return of.owner == kFirst; });
    s.light = s.current.origin + Vec3{0, 200, 90}, s.strength = 0.5f;
    f.shadows = {s};
    world::Instance mirror = *std::find_if(f.instances.begin(), f.instances.end(), [](const world::Instance &i) { return i.owner == kFirst && i.model.index == kWheel; });
    mirror.id = 5000, mirror.previous_spin = mirror.current_spin = 0;
    mirror.current = s.current * core::translation({0.3f, 1.4f, 0.3f}), mirror.previous = s.previous * core::translation({0.3f, 1.4f, 0.3f});
    f.instances.push_back(mirror);
    const std::uint32_t number = static_cast<std::uint32_t>(f.instances.size() - 1);
    render::View &v = *std::find_if(f.views.begin(), f.views.end(), [](const render::View &of) { return of.kind == render::ViewKind::main; });
    v.instances.push_back({number, 0});
    v.current.position = s.current.origin + Vec3{2.5f, 6, 2}, v.current.forward = core::normalize(Vec3{-2.2f, -5.1f, -2}), v.previous = v.current;
    const render::SideMirror told{number, town.car_assets.models[kWheel].bounds};

    struct Change {
        std::size_t darker = 0, others = 0;
        float least = 1;                                // what is left of the colour where the least is
    };
    const auto change = [&](render::Frame frame, render::Quality quality, const char *name) {
        render::RenderSettings settings;
        settings.antialiasing = render::Antialiasing::off, settings.ambient_occlusion = settings.reflections = render::Quality::off, settings.shadows = quality;
        r.set_settings(settings);
        core::Image taken[2];
        for (const bool shades : {false, true}) {
            frame.side_mirrors.clear();
            if (shades) frame.side_mirrors.push_back(told);
            CHECK(r.submit(frame).ok());
            taken[shades] = card.picture(r, shades ? name : nullptr);
        }
        Change c;
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) {
                const Vec3 was = colour_at(taken[0], x, y), is = colour_at(taken[1], x, y);
                const float by = was.x + was.y + was.z - is.x - is.y - is.z;
                c.darker += by > 6, c.others += by < 0;
                if (was.x + was.y + was.z > 90) c.least = std::min(c.least, (is.x + is.y + is.z) / (was.x + was.y + was.z));
            }
        return c;
    };
    const Change high = change(f, render::Quality::high, "side_mirror"), medium = change(f, render::Quality::medium, nullptr);
    render::Frame alone = f, inside = f, roofed = f;
    std::erase_if(std::find_if(alone.views.begin(), alone.views.end(), [](const render::View &of) { return of.kind == render::ViewKind::main; })->instances,
                  [&](const render::VisibleInstance &i) { return f.instances[i.index].owner == kFirst && f.instances[i.index].model.index == kBody; });
    for (world::Instance &i : inside.instances)
        if (i.owner == kFirst && i.model.index == kBody) i.flags.set(world::InstanceFlag::cockpit);
    roofed.shadows[0].strength = 0;
    const Change nothing[] = {change(alone, render::Quality::high, nullptr), change(inside, render::Quality::high, nullptr), change(roofed, render::Quality::high, nullptr)};
    std::printf("%s: a side mirror darkens %zu pixels of its car to %.2f, %zu are lighter; of lower quality %zu; with no body %zu, inside %zu, under a roof %zu\n", info.called().c_str(),
                high.darker, static_cast<double>(high.least), high.others, medium.darker, nothing[0].darker, nothing[1].darker, nothing[2].darker);
    CHECK(high.darker > 300 && high.others == 0 && std::abs(high.least - 0.5f) < 0.05f);
    CHECK(medium.darker + medium.others == 0);
    CHECK(nothing[0].darker < high.darker / 10 && nothing[1].darker + nothing[1].others == 0 && nothing[2].darker + nothing[2].others == 0);

    render::Frame two = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false, .players = 2});
    two.shadows = {s};
    two.instances.push_back(mirror);
    const render::SideMirror hung{static_cast<std::uint32_t>(two.instances.size() - 1), told.bounds};
    const render::ViewKind players[] = {render::ViewKind::main, render::ViewKind::player_two};
    for (render::View &of : two.views)
        if (std::ranges::find(players, of.kind) != std::end(players)) of.current.position = v.current.position, of.current.forward = v.current.forward, of.previous = of.current;
    for (const render::ViewKind shows : players) {
        render::Frame frame = two;
        std::ranges::find(frame.views, shows, &render::View::kind)->instances.push_back({hung.instance, 0});
        core::Image taken[2];
        for (const bool shades : {false, true}) {
            frame.side_mirrors.clear();
            if (shades) frame.side_mirrors.push_back(hung);
            CHECK(r.submit(frame).ok());
            taken[shades] = card.picture(r, shades && shows == render::ViewKind::main ? "side_mirror_two" : nullptr);
        }
        std::size_t changed[2] = {};                    // in the upper half, the first player's, and in the lower
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) changed[y >= kHeight / 2] += core::length(colour_at(taken[0], x, y) - colour_at(taken[1], x, y)) > 0;
        const bool second = shows == render::ViewKind::player_two;
        std::printf("%s: a side mirror in the view of player %d alone changes %zu pixels there and %zu in the other's\n", info.called().c_str(), second ? 2 : 1, changed[second], changed[!second]);
        CHECK(changed[second] > 100 && changed[!second] == 0);
    }
    CHECK(core::logged_errors() == errors);
}

// A tyre mark's piece that runs under the eye: its near end stands before the near plane, and it is to be seen down to the last row.
void test_mark_under_the_eye(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    generated::Loaded loaded;
    CHECK(generated::load(**made, town, loaded));
    Card card(info);
    for (const float near_end : {-0.1f, 0.05f, 0.3f, 0.49f, 0.52f, 1.0f}) {
        std::size_t seen[2]{};
        for (const bool towards_the_eye : {false, true}) {
            render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
            world::Camera eye;
            eye.position = {200, 0, 1.85f}, eye.forward = {1, 0, 0}, eye.up = {0, 0, 1};
            eye.fov_y = 1.17f, eye.near_distance = 0.5f, eye.far_distance = 10000;
            f.views[0].previous = f.views[0].current = eye, f.views[0].cut = true;
            render::WorldTriangles mark;
            mark.fogged = false, mark.depth_bias = towards_the_eye ? 0.03f : 0;
            for (const float x : {near_end, near_end + 3})
                for (const float y : {0.4f, -0.4f}) {
                    const core::Vec3 p{200 + x, y, 0.07f};
                    mark.vertices.push_back({p, p, {2, 0, 2, 1}, {}});
                }
            mark.indices = {0, 1, 2, 2, 1, 3};
            f.world_triangles = {mark};
            CHECK((*made)->submit(f).ok());
            const core::Image p = card.picture(**made, nullptr);
            for (std::size_t i = 0; i + 3 < p.rgba.size(); i += 4) seen[towards_the_eye] += p.rgba[i] > 150 && p.rgba[i + 1] < 90 && p.rgba[i + 2] > 150;
        }
        std::printf("%s: a mark from %.2f m before the eye: %zu pixels, %zu brought nearer\n", info.called().c_str(), static_cast<double>(near_end), seen[0], seen[1]);
        CHECK(seen[0] > 500 && seen[1] == seen[0]);
    }
    CHECK(core::logged_errors() == errors);
}

void test_layers_floor_and_sun(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Town other = town;
    for (world::Instance &i : other.scenery) i.current.origin.z += 0.02f, i.previous = i.current;          // the street 4 cm over the floor
    generated::Loaded loaded;
    CHECK(generated::load(r, other, loaded));
    Card card(info);
    const generated::Choice bare{.mirror = false, .surroundings = false, .effects = false, .hud = false};
    const render::Frame plain = generated::frame_at(loaded, other, 1, kWidth, kHeight, bare);
    auto shown = [&](const render::Frame &f, const char *name = nullptr) {
        CHECK(r.submit(f).ok());
        return card.picture(r, name);
    };
    const core::Image before = shown(plain);
    const world::Camera eye = plain.views[0].current;
    const core::Vec3 there = eye.position + core::normalize({eye.forward.x, eye.forward.y, 0}) * 5;

    render::WorldTriangles mark;
    mark.fogged = false;
    for (const auto &[x, y] : {std::pair{-1.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, 1.0f}}) {
        const core::Vec3 p{there.x + x * 0.5f, there.y + y * 0.5f + 1.5f, 0.039f};
        mark.vertices.push_back({p, p, {1, 0, 1, 1}, {}});
    }
    mark.indices = {0, 1, 2, 2, 1, 3};
    auto with_mark = [&](int layer, int least, const char *name = nullptr) {
        render::Frame f = plain;
        f.world_triangles = {mark};
        f.world_triangles[0].layer = layer;
        f.views[0].layer.least = least;
        return shown(f, name);
    };
    const core::Image none = with_mark(0, 0), own = with_mark(1, 0, "layer"), least = with_mark(0, 1, "layer_of_view");
    std::size_t marked = 0, marked_too = 0;
    for (std::size_t i = 0; i < own.rgba.size() && i < least.rgba.size(); i += 4) {
        const auto pink = [i](const core::Image &p) { return p.rgba[i] > 200 && p.rgba[i + 1] < 90 && p.rgba[i + 2] > 200; };
        marked += pink(own), marked_too += pink(least);
    }
    std::printf("%s: a mark a millimetre under the street: %zu pixels without a layer, %zu with its own, %zu with the view's\n", info.called().c_str(), compare(before, none).pixels, marked, marked_too);
    CHECK(compare(before, none).pixels == 0 && marked > 2000 && marked_too == marked);

    // Wider by a tenth: what stands in the middle stays, the right half of the picture is what it was nearer to the middle.
    render::Frame wide = plain;
    wide.views[0].stretch = 1.1f;
    const core::Image wider = shown(wide, "wider");
    const auto yellow = [](const core::Image &p) {      // the mark on the street to the right: its middle across, and down
        double x = 0, y = 0, n = 0;
        for (int row = 330; row < 400; ++row)
            for (int at = 700; at < 860; ++at)
                if (const core::Vec3 c = colour_at(p, at, row); c.x > 180 && c.y > 170 && c.z < 130) x += at, y += row, ++n;
        return n > 0 ? core::Vec2{static_cast<float>(x / n), static_cast<float>(y / n)} : core::Vec2{};
    };
    const core::Vec2 was = yellow(before), is = yellow(wider);
    std::printf("%s: a mark %.1f pixels right of the middle stands %.1f right of it in a view a tenth wider\n", info.called().c_str(), was.x - kWidth / 2, is.x - kWidth / 2);
    CHECK(was.x > 0 && core::testing::near((is.x - kWidth / 2) / (was.x - kWidth / 2), 1.1f, 0.01f) && core::testing::near(is.y, was.y, 0.5f));

    const auto body = std::find_if(plain.instances.begin(), plain.instances.end(), [](const world::Instance &i) { return i.flags.has(world::InstanceFlag::casts_shadow); });
    CHECK(body != plain.instances.end());
    if (body == plain.instances.end()) return;
    auto with_image = [&](bool under, const char *name = nullptr) {
        render::Frame f = plain;
        world::Instance image = *body;
        image.id += 1000, image.owner = image.id;
        image.current.y = image.current.y * -1.0f, image.current.z = image.current.z * -1.0f;
        image.current.origin = {there.x, there.y, 0.4f};
        image.previous = image.current;
        image.flags = world::InstanceFlags{};
        if (under) image.flags.set(world::InstanceFlag::under_floor);
        f.views[0].instances.push_back({static_cast<std::uint32_t>(f.instances.size()), 0});
        f.instances.push_back(image);
        return shown(f, name);
    };
    CHECK(compare(before, with_image(false, "image_out")).pixels > 1000);
    CHECK(compare(before, with_image(true, "image_under")).pixels == 0);

    const render::Frame effects = generated::frame_at(loaded, other, 1, kWidth, kHeight, {.mirror = false, .surroundings = false, .hud = false});
    auto with_sun = [&](int kind) {                     // 0: none, 1: over everything, 2: behind it
        render::Frame f = plain;
        f.sun = effects.sun;
        f.sun.strength = kind == 0 ? 0.0f : 1.0f;
        f.sun.position = eye.position + core::normalize({eye.forward.x, eye.forward.y, 0.12f}) * 800;
        for (world::SunLayer &l : f.sun.layers) l.size = {1.2f, 1.2f}, l.behind_all = kind == 2;
        return shown(f, kind == 2 ? "sun_behind" : nullptr);
    };
    const std::size_t over = compare(before, with_sun(1)).pixels, behind = compare(before, with_sun(2)).pixels;
    std::printf("%s: the sun changes %zu pixels over everything, %zu behind it\n", info.called().c_str(), over, behind);
    CHECK(compare(before, with_sun(0)).pixels == 0 && behind > 500 && behind < over);
    CHECK(core::logged_errors() == errors);
}

// Occlusion at the picture's right and lower edge, where a pixel has no neighbour on one side: no darker than a little further in.
void test_occlusion_at_the_edge(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    Card card(info);
    int right[2] = {}, lower[2] = {};                   // lines of pixels darker at the edge than further in; lighter
    for (const double seconds : {1.0, 2.0, 3.0, 4.0}) {
        const auto shown = [&](render::Quality occlusion) {
            CHECK(r.submit(generated::frame_at(loaded, town, seconds, kWidth, kHeight, {.cars = false, .mirror = false, .effects = false, .hud = false})).ok());
            render::RenderSettings s;
            s.antialiasing = render::Antialiasing::off, s.bloom = 0, s.ambient_occlusion = occlusion;
            r.set_settings(s);
            return card.picture(r, nullptr);
        };
        const core::Image with = shown(render::Quality::high), without = shown(render::Quality::off);
        if (with.rgba.empty() || without.rgba.empty()) return;
        const auto lost = [&](int x, int y) { return colour_at(without, x, y).y - colour_at(with, x, y).y; };
        const auto look = [](int (&count)[2], float edge, float inside) { count[0] += edge > inside + 4, count[1] += edge + 4 < inside; };
        for (int y = 0; y < kHeight; ++y) look(right, lost(kWidth - 1, y), lost(kWidth - 13, y));
        for (int x = 0; x < kWidth; ++x) look(lower, lost(x, kHeight - 1), lost(x, kHeight - 13));
    }
    std::printf("%s: occlusion at the edge: right %d darker, %d lighter; lower %d darker, %d lighter\n", info.called().c_str(), right[0], right[1], lower[0], lower[1]);
    CHECK(right[0] < 100 && lower[0] < 100);
    CHECK(core::logged_errors() == errors);
}

// A second scenery while the first is drawn: the card's list of things has to grow for it. The town laid out once more, in front of
// thousands of things far away, must look as before.
void test_growing(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    Card card(info);
    auto picture = [&] {
        CHECK(r.submit(generated::frame_at(loaded, town, 1, kWidth, kHeight)).ok());
        return card.picture(r, nullptr);
    };
    const core::Image before = picture();
    std::vector<world::Instance> many = town.scenery;
    while (many.size() < 20000) {
        many.push_back(town.scenery[many.size() % town.scenery.size()]);
        many.back().current.origin.x += 90000;
        many.back().previous = many.back().current;
    }
    const auto second = r.add_scenery(loaded.scenery_library, many);
    CHECK(second.ok());
    if (!second) return;
    r.remove_scenery(std::exchange(loaded.scenery, *second));
    const core::Image after = picture();
    if (!before.rgba.empty() && !after.rgba.empty()) CHECK(compare(before, after).pixels == 0);
    CHECK(core::logged_errors() == errors);
}

// New cars all the time, each on the card for a few pictures only: what is drawn stays right, and whoever adds them never waits for the
// pictures on their way (a race stood still for a moment at every new thing, 2026-12-23).
void test_coming_and_going(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    Card card(info);
    const auto show = [&] { CHECK(r.submit(generated::frame_at(loaded, town, 1, kWidth, kHeight)).ok()); };
    show();
    const core::Image before = card.picture(r, nullptr);
    std::vector<double> took;
    for (int i = 0; i < 24; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const auto car = r.add_library(town.car_assets);
        CHECK(car.ok());
        if (!car) return;
        const auto dent = r.add_dynamic_mesh(*car, town.car_assets.models[0].lods[0].mesh);
        took.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        CHECK(dent.ok());
        if (!dent) return;
        r.remove_dynamic_mesh(std::exchange(loaded.dent, *dent));
        r.remove_library(std::exchange(loaded.car_library, *car));
        show();
        CHECK(r.draw(1) == render::DrawResult::drawn);
    }
    const double picture = r.times().gpu_ms;
    const core::Image after = card.picture(r, nullptr);
    if (!before.rgba.empty() && !after.rgba.empty()) CHECK(compare(before, after).pixels == 0);
    std::sort(took.begin(), took.end());
    std::printf("%s: a new car in %.2f ms, at most %.2f; a picture takes the card %.2f\n", info.called().c_str(), took[took.size() / 2], took.back(), picture);
    if (picture > 8) CHECK(took[took.size() / 2] < picture / 2);
    CHECK(core::logged_errors() == errors);
}

core::Result<core::Image> read(const std::string &file)
{
    const auto bytes = core::read_file(file);
    if (!bytes) return core::Error{bytes.error()};
    return core::decode_png(*bytes);
}

// The same picture, however the card is talked to. Of squares of sixteen pixels, for one card may read a far texture a little sharper by
// the one way than by the other.
void compare_the_two_ways(bool integrated)
{
    constexpr int kSide = 16;
    constexpr double kMost = 3;                         // of 255: half a level of detail less in one of them (card/level_check.h) made 5.7
    double farthest = 0;
    for (const std::string &name : g_pictures) {
        const auto one = read(file_of(name, integrated, render::CardApi::vulkan)), two = read(file_of(name, integrated, render::CardApi::direct3d11));
        CHECK(one.ok() && two.ok() && one->width == two->width && one->height == two->height);
        if (!one.ok() || !two.ok() || one->width != two->width || one->height != two->height) continue;
        double most = 0;
        for (int y = 0; y + kSide <= one->height; y += kSide) {
            for (int x = 0; x + kSide <= one->width; x += kSide) {
                core::Vec3 sum;
                for (int i = 0; i < kSide * kSide; ++i) sum += colour_at(*one, x + i % kSide, y + i / kSide) - colour_at(*two, x + i % kSide, y + i / kSide);
                for (const float c : {sum.x, sum.y, sum.z}) most = std::max(most, std::abs(double{c}) / (kSide * kSide));
            }
        }
        if (most > kMost) std::printf("%s: a square of the picture by Direct3D 11 is %.1f of 255 away from Vulkan's\n", file_of(name, integrated, render::CardApi::direct3d11).c_str(), most);
        CHECK(most <= kMost);
        farthest = std::max(farthest, most);
    }
    std::printf("%s: %zu pictures by Direct3D 11 and by Vulkan, their squares at most %.1f of 255 apart\n", integrated ? "the card in the processor" : "the card of its own", g_pictures.size(), farthest);
}

} // namespace

void test_pictures(const char *only, std::string_view group)
{
    core::JobPool jobs(5);
    const generated::Town town = generated::make_town();
    int drawn[2] = {};                  // ways, by the card's being in the processor
    for (const render::CardApi api : {render::CardApi::vulkan, render::CardApi::direct3d11}) {
        const std::string word = api == render::CardApi::vulkan ? "vulkan" : "direct3d11";
        if (only && word != only) continue;
#ifndef _WIN32
        if (api == render::CardApi::direct3d11) continue;
#endif
        const auto cards = render::list_devices(api);
        CHECK(cards.ok());
        if (!cards) continue;
        for (const render::DeviceInfo &one : *cards) {
            if (!one.lacks.empty()) {
                std::printf("%s lacks %s\n", one.name.c_str(), one.lacks.c_str());
                continue;
            }
            ++drawn[one.integrated];
            const int errors = core::logged_errors();
            const CardOf info{one, api};
            for (const auto test : {test_card, test_misread_counts, test_occlusion_at_the_edge, test_growing, test_coming_and_going, test_small_smoke, test_smoke_of_the_windows_size, test_own_light_and_height, test_slides, test_surroundings_of_two, test_views_apart, test_mirror_roof, test_masked_quads, test_strong_gloss, test_cloth, test_shadows, test_side_mirrors, test_two_players, test_every_effect, test_mark_under_the_eye, test_layers_floor_and_sun, test_light_rules, test_ranks, test_filter, test_cockpit, test_effects, test_joined, test_past_white}) {
                if (core::logged_errors() != errors) {  // what is wrong on one card may hang it
                    std::printf("%s: the rest is not tried\n", info.called().c_str());
                    break;
                }
                const bool of_light = test == test_light_rules || test == test_ranks || test == test_filter || test == test_cockpit || test == test_effects || test == test_mirror_roof;
                if (group.empty() || (group == "light" && of_light) || (group == "joined" && test == test_joined) || (group == "white" && test == test_past_white) || (group == "two" && test == test_two_players) || (group == "every" && test == test_every_effect) || (group == "counted" && test == test_misread_counts)) test(info, jobs, town);
            }
        }
    }
    for (const bool integrated : {false, true})
        if (drawn[integrated] == 2) compare_the_two_ways(integrated);
}
