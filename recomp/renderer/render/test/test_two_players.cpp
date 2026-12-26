// Two players see what one does. A view half as high with the same lens is the middle band of the whole picture, pixel for pixel: whatever
// an effect takes from the height of its own picture shows here.
#include <algorithm>
#include <cmath>

#include "core/log.h"
#include "picture_tools.h"
#include "test_pictures.h"

namespace {

using core::Vec3;

// The shades' pattern repeats each 8 pixels and their coarser depths go by up to 64: a quarter of the height is a multiple of both, or the two
// pictures would have other looks at the same places.
constexpr int kWide = 1280, kHigh = 1024;

struct Case {
    const char *name;
    generated::Choice what;
    render::RenderSettings settings;
    bool focus = false;
    bool grain = false;                 // holes are drawn by a grain that goes by the pixel's number: alike on the mean
    std::size_t pixels = 0;             // so many may differ
};

render::View &main_view(render::Frame &f)
{
    return *std::find_if(f.views.begin(), f.views.end(), [](const render::View &v) { return v.kind == render::ViewKind::main; });
}

// The same step for two: the first player has the camera of the one, a picture half as high above the second's.
render::Frame for_two(const render::Frame &one)
{
    render::Frame f = one;
    render::View &first = main_view(f);
    for (world::Camera *c : {&first.previous, &first.current}) c->fov_y = 2 * std::atan(std::tan(c->fov_y * 0.5f) * 0.5f), c->share = 0.5f;
    first.place = {{0, 0}, {1, 0.5f}};
    render::View second = first;
    second.kind = render::ViewKind::player_two, second.player = 1;
    second.place = {{0, 0.5f}, {1, 1}};
    f.views.push_back(second);
    return f;
}

} // namespace

void test_two_players(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    auto made = render::Renderer::create({.api = info.api, .width = kWide, .height = kHigh, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    Card card(info);
    generated::Loaded loaded;
    CHECK(generated::load(r, town, loaded));
    using Q = render::Quality;
    const render::RenderSettings bare{.antialiasing = render::Antialiasing::off, .ambient_occlusion = Q::off, .shadows = Q::off, .reflections = Q::off, .particles = Q::low, .depth_of_field = false};
    const auto with = [&](auto change) { render::RenderSettings s = bare; change(s); return s; };
    const generated::Choice street{.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false};
    const generated::Choice cars{.mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false};
    const generated::Choice smoke{.cars = false, .mirror = false, .surroundings = false, .hud = false, .fog = false, .person = false};
    const generated::Choice lamps{.mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .lamps = true};
    const generated::Choice all{.mirror = false, .hud = false};
    const Case cases[] = {
        {"street", street, bare},
        {"fog", {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .person = false}, bare},
        {"cars", cars, bare},
        {"shadows", cars, with([](auto &s) { s.shadows = Q::high; })},
        {"lamps", lamps, with([](auto &s) { s.shadows = Q::high; })},
        {"smoke and sun", smoke, bare},
        {"soft smoke", smoke, with([](auto &s) { s.particles = Q::high; })},
        {"reflections", {.mirror = false, .effects = false, .hud = false, .fog = false}, with([](auto &s) { s.reflections = Q::high; })},
        {"smaa", cars, with([](auto &s) { s.antialiasing = render::Antialiasing::smaa; })},
        {"taa", cars, with([](auto &s) { s.antialiasing = render::Antialiasing::taa; }), false, true},
        {"bloom", cars, with([](auto &s) { s.bloom = 1; })},
        {"focus", cars, with([](auto &s) { s.depth_of_field = true; }), true},
        {"occlusion low", cars, with([](auto &s) { s.ambient_occlusion = Q::low; })},
        {"occlusion high", cars, with([](auto &s) { s.ambient_occlusion = Q::high; })},
        {"all", all, {}, false, false, 40},
    };
    constexpr int kWarmUp = 12;                         // pictures: the edges are joined out of so many
    constexpr int kEdge = 64;                           // rows: past a view's edge its effects know nothing of the world
    int farthest = 0;
    for (const Case &c : cases) {
        r.set_settings(c.settings);
        render::Frame one = generated::frame_at(loaded, town, 1, kWide, kHigh, c.what);
        if (c.focus)
            for (world::Camera *k : {&main_view(one).previous, &main_view(one).current}) k->focus_near = 1 / 8.0f, k->focus_far = 1 / 12.0f, k->focus_fade = 0.04f;
        CHECK(r.submit(one).ok());
        const core::Image whole = card.picture(r, nullptr, kWarmUp);
        CHECK(r.submit(for_two(one)).ok());
        const core::Image halves = card.picture(r, nullptr, kWarmUp);
        if (whole.rgba.size() != halves.rgba.size() || whole.rgba.empty()) return;
        Difference d;
        float most_of_a_square = 0;                     // 16 by 16 pixels, on the mean
        for (int top = kEdge; top + 16 <= kHigh / 2 - kEdge; top += 16)
            for (int left = 0; left < kWide; left += 16) {
                Vec3 changed{};
                for (int y = top; y < top + 16; ++y)
                    for (int x = left; x < left + 16; ++x) {
                        const Vec3 apart = colour_at(halves, x, y) - colour_at(whole, x, y + kHigh / 4);
                        const int most = static_cast<int>(std::max({std::abs(apart.x), std::abs(apart.y), std::abs(apart.z)}));
                        changed += apart;
                        d.most = std::max(d.most, most), d.pixels += most > 2;
                    }
                most_of_a_square = std::max({most_of_a_square, std::abs(changed.x) / 256, std::abs(changed.y) / 256, std::abs(changed.z) / 256});
            }
        const bool alike = c.grain ? most_of_a_square < 2.5f : d.pixels <= c.pixels && most_of_a_square < 0.75f;
        CHECK(alike);
        if (!alike) std::printf("%s, %s: two players' picture is at most %d of 255 from one player's, %zu pixels by more than 2, squares by %.2f\n", info.called().c_str(), c.name, d.most, d.pixels, static_cast<double>(most_of_a_square));
        farthest = std::max(farthest, c.grain ? 0 : d.most);
    }
    std::printf("%s: two players see what one does, %zu effects; at most %d of 255 apart\n", info.called().c_str(), std::size(cases), farthest);
    CHECK(core::logged_errors() == errors);
}
