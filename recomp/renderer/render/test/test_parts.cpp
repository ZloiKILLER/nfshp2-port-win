#include <cmath>
#include <set>

#include "core/testing.h"
#include "render/culling.h"
#include "render/packed_vertex.h"
#include "render/small_smoke.h"
#include "render/step.h"
#include "render/time_log.h"
#include "render/card/range_allocator.h"
#include "test_pictures.h"

namespace {

// Which clouds of smoke get a picture of their own: by how much of the screen their squares cover.
void test_clouds()
{
    render::View view;
    view.current.position = {100, 50, 10};
    view.current.forward = {1, 0, 0};
    view.previous = view.current;
    const render::Extent screen{1920, 1080};
    const render::ViewMath math = render::math_of(view, 1, 16.0f / 9);
    auto puff = [](float ahead, float side, float size) {
        render::ParticleRecord p;
        p.before = p.now = {100 + ahead, 50 + side, 10};
        p.size = {size, size, size, size};
        p.kind = {0.4f, 0, 1, 0};
        return p;
    };
    const std::vector<render::ParticleRecord> one{puff(20, 0, 2)};
    const render::CloudSize c = render::size_of_cloud(one, math, 1, screen);
    const float metre = 1080 / (2 * math.tan_y * 20);
    CHECK(core::testing::near(static_cast<float>(c.drawn), 4 * metre * metre, 4 * metre * metre * 0.01f));
    CHECK(core::testing::near((c.left + c.right) / 2, 960, 0.5f) && core::testing::near((c.top + c.bottom) / 2, 540, 0.5f));
    CHECK(!render::worth_its_own_picture(c, 4));
    // behind the camera, or past the side: nothing of it
    for (const auto &away : {puff(-5, 0, 2), puff(0, 0, 2), puff(20, 500, 2)}) {
        const render::CloudSize none = render::size_of_cloud(std::vector{away}, math, 1, screen);
        CHECK(none.drawn == 0 && none.around() == 0 && !render::worth_its_own_picture(none, 4));
    }
    // many over one another; the same far off
    const std::vector<render::ParticleRecord> many(200, puff(8, 0.5f, 3)), far(200, puff(200, 0, 3));
    CHECK(render::worth_its_own_picture(render::size_of_cloud(many, math, 1, screen), 4));
    CHECK(!render::worth_its_own_picture(render::size_of_cloud(far, math, 1, screen), 4));
    // one across the whole screen covers it once, and no more of it
    const render::CloudSize near = render::size_of_cloud(std::vector{puff(1, 0, 40)}, math, 1, screen);
    CHECK(near.left == 0 && near.top == 0 && near.right == 1920 && near.bottom == 1080 && near.drawn <= 1920.0 * 1080 * 1.001);
}

// A picture of its own costs the laying over all round the cloud, and saves the less the fewer pixels a texel of it stands for.
void test_worth()
{
    auto cloud = [](double times) {                     // a square of a thousand pixels, covered so many times
        render::CloudSize c{100, 100, 1100, 1100, 0};
        c.drawn = times * c.around();
        return c;
    };
    CHECK(render::worth_its_own_picture(cloud(1.01), 4) && !render::worth_its_own_picture(cloud(0.99), 4));
    CHECK(render::worth_its_own_picture(cloud(1.5), 2) && !render::worth_its_own_picture(cloud(1.1), 2));
    CHECK(render::worth_its_own_picture(cloud(4), 1.2f) && !render::worth_its_own_picture(cloud(2), 1.2f));
    CHECK(!render::worth_its_own_picture(cloud(1000), 1));                  // it would save nothing
    render::CloudSize small{0, 0, 100, 100, 400000};
    CHECK(!render::worth_its_own_picture(small, 4) && !render::worth_its_own_picture(small, 2));
}

// What large clouds are drawn into: a quarter of the picture at medium; at high what the window shows of it, where that is less.
void test_smoke_grid()
{
    using render::Quality;
    auto is = [](const render::SmokeGrid &g, render::Extent size, render::Vec2 part) { return g.size.width == size.width && g.size.height == size.height && g.part == part; };
    CHECK(is(render::smoke_grid(Quality::medium, {1920, 1080}, {1920, 1080}), {480, 270}, {4, 4}));
    CHECK(is(render::smoke_grid(Quality::medium, {3842, 2163}, {1921, 1081}), {961, 541}, {4, 4}));                  // rounded up: the edge is in it too
    CHECK(is(render::smoke_grid(Quality::high, {3840, 2160}, {1920, 1080}), {1920, 1080}, {2, 2}));
    CHECK(is(render::smoke_grid(Quality::high, {2688, 756}, {1920, 540}), {1920, 540}, {1.4f, 1.4f}));
    for (const render::Extent size : {render::Extent{1920, 1080}, {1152, 648}}) CHECK(is(render::smoke_grid(Quality::high, size, {1920, 1080}), size, {1, 1}));
    for (const Quality q : {Quality::off, Quality::low}) CHECK(is(render::smoke_grid(q, {3840, 2160}, {1920, 1080}), {3840, 2160}, {1, 1}));
}

// Of the smaller picture only the texels a cloud is laid over by are drawn: every one the shader looks at is among them, with one more round
// it for the card's own way of counting, and they are whole tiles, or as far as the picture goes.
void test_smoke_texels()
{
    int looked = 0, wrong = 0;
    for (const render::Extent size : {render::Extent{2400, 1080}, {3088, 1440}, {641, 363}, {1792, 1008}}) {
        for (const render::SmokeGrid grid : {render::smoke_grid(render::Quality::medium, size, size), render::SmokeGrid{{1280, 720}, {1.4f, 1.4f}}}) {
            if (grid.part.x != 4 && size.width != 1792) continue;
            for (std::uint32_t i = 0; i < 400; ++i) {
                const float left = static_cast<float>(i * 7919 % (size.width - 1)), top = static_cast<float>(i * 104729 % (size.height - 1));
                const render::CloudSize cloud{left, top, std::min(left + 1 + static_cast<float>(i * 31 % 900), static_cast<float>(size.width)),
                                              std::min(top + 1 + static_cast<float>(i * 17 % 700), static_cast<float>(size.height)), 1};
                const render::PixelRect laid = render::laid_over(cloud, grid, size), drawn = render::texels_for(laid, grid);
                auto row = [&](std::int32_t at, std::uint32_t count, float part, std::uint32_t all, std::int32_t first, std::uint32_t texels) {
                    const auto last = static_cast<std::int32_t>(all) - 1, end = first + static_cast<std::int32_t>(texels);
                    for (const std::int32_t pixel : {at, at + static_cast<std::int32_t>(count) - 1}) {
                        const auto corner = static_cast<std::int32_t>(std::floor((static_cast<float>(pixel) + 0.5f) / part - 0.5f));        // smoke_over.frag
                        for (int k = -1; k <= 2; ++k) wrong += std::clamp(corner + k, 0, last) < first || std::clamp(corner + k, 0, last) >= end;
                    }
                    wrong += first < 0 || end > last + 1 || first % 32 != 0 || (end % 32 != 0 && end != last + 1);
                    ++looked;
                };
                row(laid.x, laid.size.width, grid.part.x, grid.size.width, drawn.x, drawn.size.width);
                row(laid.y, laid.size.height, grid.part.y, grid.size.height, drawn.y, drawn.size.height);
            }
        }
    }
    CHECK(looked == 4000 && wrong == 0);
}

// Ten seconds of pictures: the means, and the heaviest one with what it waited for.
void test_time_log()
{
    render::TimeLog log;
    render::FrameTimes t;
    t.cpu_ms = 3, t.card_wait_ms = 0.5, t.window_wait_ms = 1.5, t.show_ms = 0.25, t.gpu_ms = 2, t.gpu_free_ms = 5, t.smoke = 1, t.draws = 100, t.triangles = 1000;
    t.passes = {{"world", 1.5}, {"see-through", 0.5}};
    std::vector<std::string> lines;
    for (int i = 0; i < 100 && lines.empty(); ++i) {
        if (i % 2 == 0) log.planned(i == 40 ? 6 : 2);
        render::FrameTimes one = t;
        if (i == 50) {
            one.gpu_ms = 12, one.card_wait_ms = 7, one.window_wait_ms = 0, one.cpu_ms = 8, one.gpu_free_ms = 0.5, one.smoke = 41, one.smoke_smaller = 40;
            one.passes = {{"world", 1.5}, {"see-through", 10.5}};
        }
        lines = log.add(one, 100 + i * 0.1);
        CHECK(lines.empty() || i == 99 || i == 100);
    }
    CHECK(lines.empty());                               // 9.9 seconds
    lines = log.add(t, 110);
    CHECK(lines.size() == 3);
    if (lines.size() != 3) return;
    for (const std::string &l : lines) std::printf("  %s\n", l.c_str());
    auto says = [](const std::string &line, const char *what) { return line.find(what) != std::string::npos; };
    // 101 pictures in ten seconds; 2 + 10 / 101 ms on the card
    CHECK(says(lines[0], "10 pictures a second; processor 3.05 ms, card 2.10 ms: world 1.50 see-through 0.60; 100 draws, 1000 triangles"));
    CHECK(says(lines[1], "0.56 for the card") && says(lines[1], "1.49 for the window") && says(lines[1], "shown in 0.25") && says(lines[1], "planned in 2.08") && says(lines[1], "at most 6.00"));
    CHECK(says(lines[1], "free 4.96") && says(lines[1], "smoke over 1.4 screens, 0.4 of them smaller"));
    CHECK(says(lines[2], "card 12.00 ms: world 1.50 see-through 10.50") && says(lines[2], "processor 8.00 ms") && says(lines[2], "7.00 for the card"));
    CHECK(says(lines[2], "0.00 for the window") && says(lines[2], "free 0.50") && says(lines[2], "smoke over 41.0 screens, 40.0 of them smaller"));
    // the next ten seconds know nothing of these
    for (int i = 1; i < 100; ++i) CHECK(log.add(t, 110 + i * 0.1).empty());
    lines = log.add(t, 120);
    CHECK(lines.size() == 3 && says(lines[2], "card 2.00 ms") && says(lines[0], "card 2.00 ms"));
}

// Things are shown wider than they are: the view sees as much less at its sides, and its height stays.
void test_stretch()
{
    render::View view;
    view.current.forward = {1, 0, 0};
    view.previous = view.current;
    const render::ViewMath plain = render::math_of(view, 1, 16.0f / 9);
    CHECK(core::testing::near(plain.tan_x, plain.tan_y * 16 / 9, 1e-5f));
    view.stretch = 1.08f;
    const render::ViewMath wider = render::math_of(view, 1, 16.0f / 9);
    CHECK(core::testing::near(wider.tan_x * 1.08f, plain.tan_x, 1e-5f) && wider.tan_y == plain.tan_y);
    view.mirrored = true;
    CHECK(render::math_of(view, 1, 16.0f / 9).tan_x == -wider.tan_x);
}

// With pictures in between, the water has the next one at every step of the world, however the game's clock is rounded.
void test_water()
{
    render::StockMaterial water;
    for (std::uint32_t i = 0; i < 45; ++i) water.pictures.push_back(100 + i);
    water.pictures_per_second = 60;
    water.in_between = 3;
    render::Frame frame;
    const auto picture_at = [&](const render::StockMaterial &material, double scene_seconds, double animation_step) {
        frame.scene_seconds = scene_seconds;
        frame.animation_step = animation_step;
        return render::picture_at(material, frame);
    };
    int wrong = 0, wrong_as_it_was = 0;
    for (int step = 1; step < 60 * 3600; ++step) {
        const double clock = static_cast<double>(static_cast<float>(step) / 60.0f);             // the game's is a float
        wrong += picture_at(water, clock, 0) != 100u + static_cast<std::uint32_t>(step % 45);
        wrong_as_it_was += picture_at(water, clock, 1.0 / 30) != 100u + static_cast<std::uint32_t>(step % 45 / 3 * 3);
    }
    CHECK(wrong == 0 && wrong_as_it_was == 0);
    water.pictures_per_second = 30;     // large ones: every second step
    wrong = 0;
    for (int step = 1; step < 60 * 3600; ++step) wrong += picture_at(water, static_cast<double>(static_cast<float>(step) / 60.0f), 0) != 100u + static_cast<std::uint32_t>(step / 2 % 45);
    CHECK(wrong == 0);
    render::StockMaterial lamp;         // it blinks
    lamp.pictures = {7, 8};
    lamp.pictures_per_second = 2;
    CHECK(picture_at(lamp, 0.49, 0) == 7 && picture_at(lamp, 0.51, 0) == 8 && picture_at(lamp, 1.01, 0) == 7);
    // One that goes by the real clock does so while the scene's stands.
    lamp.pictures_in_real_time = true;
    frame.seconds = 7.1;                // how long a step lasts is not what goes by here
    frame.real_seconds = 0.49;
    CHECK(picture_at(lamp, 3.6, 0) == 7);
    frame.real_seconds = 0.51;
    CHECK(picture_at(lamp, 3.6, 0) == 8);
}

// A motion whose last frame is the first again turns evenly, also over its end.
void test_propeller()
{
    world::RigidMotion motion;
    for (int i = 0; i <= 30; ++i) motion.frames.push_back(core::rotation_z(core::kPi * 2 / 30 * static_cast<float>(i % 30)));
    motion.frames_per_second = 30;
    motion.ends_as_it_begins = true;
    CHECK(render::frames_of_a_round(motion, 0) == 30 && render::frames_of_a_round(motion, 1.0 / 30) == 31);
    render::Mover m;
    m.motion = &motion;
    m.motion_frames = render::frames_of_a_round(motion, 0);
    float least = 10, most = 0;
    core::Vec3 before;
    for (int i = 0; i < 288; ++i) {     // two rounds at 144 pictures a second
        const core::Vec3 tip = render::place_of(m, 1, i / 144.0, 1.0 / 60, {}).x;
        if (i > 0) least = std::min(least, core::length(tip - before)), most = std::max(most, core::length(tip - before));
        before = tip;
    }
    CHECK(least > most * 0.95f && most < 0.05f);
}

// A sign of two plates that meet in a corner, looked at from all round, near and far, turned any way: its front is never left out, its
// back is once nothing else can be seen.
void test_facing()
{
    int fronts = 0, fronts_gone = 0, backs = 0, backs_gone = 0;
    for (const float half_corner : {0.0f, core::kPi / 4}) {
        render::SubmeshRecord s;
        s.half_size = {1, half_corner > 0 ? 1.0f : 0.0f, 1, std::sin(half_corner)};
        s.cone = {0, -1, 0, 0};         // it faces -y
        for (int turn = 0; turn < 12; ++turn)
            for (int around = 0; around < 72; ++around)
                for (const float away : {3.0f, 8.0f, 20.0f, 60.0f, 300.0f}) {
                    const float turned = core::kPi / 6 * static_cast<float>(turn) + 0.1f, from = core::kPi / 36 * static_cast<float>(around);
                    const core::Affine place = core::rotation_z(turned);
                    const core::Vec3 to_eye = place.x * std::sin(from) - place.y * std::cos(from), at = -to_eye * away;     // 0: straight before it
                    const render::ObjectRecord o{{place.x.x, place.y.x, place.z.x, at.x}, {place.x.y, place.y.y, place.z.y, at.y}, {place.x.z, place.y.z, place.z.z, at.z}};
                    render::CullView view;
                    for (core::Vec4 &p : view.planes) p = {0, 0, 0, 1};             // everything is in the frame
                    const bool shown = render::in_the_frame(view, o, s);
                    // a plate's front can be seen from less than a quarter turn off its own way, which is half_corner off the sign's
                    const float off = std::abs(core::kPi - std::abs(from - core::kPi));
                    if (off < core::kPi / 2 + half_corner) ++fronts, fronts_gone += !shown;
                    else if (away >= 20 && off > core::kPi / 2 + half_corner + 0.5f) ++backs, backs_gone += !shown;
                }
    }
    std::printf("facing: %d of %d fronts left out, %d of %d backs\n", fronts_gone, fronts, backs_gone, backs);
    CHECK(fronts > 1000 && fronts_gone == 0 && backs > 500 && backs_gone == backs);
}

// A face of a car's surroundings that looks only so far: what lies wholly farther ahead is left out, and nothing else.
void test_farthest()
{
    render::View face;
    face.kind = render::ViewKind::reflection_face;
    face.current.forward = {1, 0, 0}, face.current.up = {0, 0, 1};
    face.current.fov_y = core::kPi / 2;
    face.current.far_distance = 10000;
    face.cut = true;
    render::SubmeshRecord s;
    s.half_size = {1, 1, 1, 1};
    const auto shown = [&](float farthest, core::Vec3 at) {
        face.farthest = farthest;
        const render::CullView view = render::cull_view(render::math_of_face(face, true, 1), {64, 64}, 0);
        return render::in_the_frame(view, {{1, 0, 0, at.x}, {0, 1, 0, at.y}, {0, 0, 1, at.z}}, s);
    };
    CHECK(shown(0, {40, 0, 0}) && shown(0, {5000, 0, 0}) && !shown(0, {40, 60, 0}));
    CHECK(!shown(32, {40, 0, 0}) && shown(32, {32.5f, 0, 0}) && !shown(32, {33.5f, 0, 0}) && shown(32, {31, 30, 0}) && !shown(32, {20, 40, 0}));
}

} // namespace

// The lens of the game's fly-over: it looks at 60 metres and is sharp for 15 either way. Its own table, by the distance in metres.
void test_lens()
{
    world::Camera c;
    for (const float away : {1.0f, 30.0f, 5000.0f}) CHECK(world::softness(c, 1 / away) == 0);       // no focus
    c.focus_near = 1.0f / 45, c.focus_far = 1.0f / 75, c.focus_fade = 24.0f / 2048 / 0.5f;
    for (const auto &[away, soft] : {std::pair{5.0f, 1.0f}, {25.0f, 0.77f}, {35.0f, 0.28f}, {50.0f, 0.0f}, {80.0f, 0.03f}, {150.0f, 0.28f}, {400.0f, 0.46f}})
        CHECK(core::testing::near(world::softness(c, 1 / away), soft, 0.02));
    // it is put on and taken off at once, not over a step
    const world::Camera none;
    CHECK(world::between(none, c, 0.5f).focus_fade == c.focus_fade && world::between(none, c, 0.5f).focus_far == c.focus_far && world::between(c, none, 0.5f).focus_fade == 0);
}

// A pixel and its depth back to the place it shows, also where the picture is shifted.
void test_way_back()
{
    render::View view;
    view.current.position = {100, 50, 10};
    view.current.forward = {1, 0.2f, -0.1f};
    view.previous = view.current;
    const render::Extent size{1600, 900};
    for (const core::Vec2 by : {core::Vec2{}, core::Vec2{-0.192f, 0}, core::Vec2{0.1f, 0.3f}}) {
        const render::ViewMath m = render::shifted(render::math_of(view, 1, 16.0f / 9), by);
        const core::Vec3 place{130, 52, 9}, from_corner = m.camera.position - core::Vec3{120, 40, 3};
        const core::Vec4 clip = m.to_clip * core::vec4(place - m.camera.position, 1);
        const core::Vec4 pixel{(clip.x / clip.w + 1) * 0.5f * 1600, (clip.y / clip.w + 1) * 0.5f * 900, clip.z / clip.w, 1};
        const float one_over = pixel.z * m.depth_line.x + m.depth_line.y;
        for (const core::Vec3 v : {core::Vec3{1, 0, 0}, core::Vec3{0, 1, 0}, core::Vec3{0.3f, 0.1f, 0.7f}}) {
            const float along = core::dot(render::row_along(m, size, v, from_corner), pixel) / one_over;
            CHECK(core::testing::near(along, core::dot(place - core::Vec3{120, 40, 3}, v), 0.01f));
        }
    }
}

void test_parts()
{
    test_way_back();
    test_lens();
    test_facing();
    test_farthest();
    test_clouds();
    test_worth();
    test_smoke_grid();
    test_smoke_texels();
    test_time_log();
    test_stretch();
    test_water();
    test_propeller();
    for (const float v : {0.0f, 1.0f, -2.5f, 0.33325195f, 65504.0f, 0.00006103515625f}) CHECK(render::from_half(render::half_of(v)) == v);
    CHECK(core::testing::near(render::from_half(render::half_of(3.14159f)), 3.14159f, 0.001));

    render::RangeAllocator room(100);
    const auto a = room.take(40), b = room.take(40), c = room.take(40);
    CHECK(a && b && !c);
    if (a && b) {
        room.give_back(*a, 40);
        const auto d = room.take(10);
        CHECK(d && *d == *a);
        room.give_back(*b, 40);
        if (d) room.give_back(*d, 10);
        CHECK(room.take(100).has_value());
    }
}
