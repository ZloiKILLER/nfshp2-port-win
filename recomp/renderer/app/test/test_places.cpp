// What the game's side of the renderer is given and what it makes of it: focus, the picture's box, the shade under a car, places a step before.
#include <array>
#include <cmath>
#include <span>
#include <vector>

#include "app/camera_focus.h"
#include "app/car_shade.h"
#include "app/last_places.h"
#include "app/picture_box.h"
#include "app/squares_before.h"
#include "app/test/parts.h"
#include "core/testing.h"

using core::Affine;
using core::Vec3;
using core::testing::near;

namespace {

bool close(Vec3 a, Vec3 b, float by = 1e-3f) { return core::length(a - b) <= by; }

void test_focus()
{
    // worked out from the game's own table of depths, for its fly-over of a track and for a car in a scene
    struct Known {
        float distance, depth, at, soft;
    };
    constexpr Known kKnown[] = {{60, 30, 5, 1},       {60, 30, 25, 0.77f},  {60, 30, 35, 0.28f},  {60, 30, 50, 0},      {60, 30, 80, 0.03f},
                                {60, 30, 150, 0.28f}, {60, 30, 400, 0.46f}, {45, 7.5f, 25, 0.69f}, {45, 7.5f, 80, 0.32f}, {45, 7.5f, 400, 0.75f}};
    for (const Known &k : kKnown) {
        world::Camera c;
        app::set_focus(c, k.distance, k.depth, 24);
        CHECK(near(world::softness(c, 1 / k.at), k.soft, 0.05));
    }
    world::Camera near_one;                             // the sharp part begins 2 m ahead: nothing before it is soft
    app::set_focus(near_one, 4, 4, 24);
    CHECK(world::softness(near_one, 1 / 0.6f) == 0 && world::softness(near_one, 1 / 5.0f) == 0 && world::softness(near_one, 1 / 100.0f) == 1);
    world::Camera none;
    app::set_focus(none, 0, 0, 24);
    CHECK(none.focus_fade == 0);
    // with a nearer near plane the same steps lie nearer
    world::Camera close_up;
    close_up.near_distance = 0.25f;
    app::set_focus(close_up, 60, 30, 24);
    CHECK(near(world::softness(close_up, 1 / 400.0f), 0.23, 0.03));
}

void test_box()
{
    using app::PictureBox;
    constexpr float kOld = 4.0f / 3, kWide = 16.0f / 9;
    CHECK((app::picture_box(1920, 1080, kWide) == PictureBox{0, 0, 1920, 1080}));
    CHECK((app::picture_box(1366, 768, kWide) == PictureBox{0, 0, 1366, 768}));                 // 1365.3 of them: no bar of a pixel
    CHECK((app::picture_box(1920, 1080, kOld) == PictureBox{240, 0, 1440, 1080}));
    CHECK((app::picture_box(1600, 1200, kWide) == PictureBox{0, 150, 1600, 900}));              // a window higher than its picture
    CHECK((app::picture_box(1000, 1200, kOld) == PictureBox{0, 225, 1000, 750}));
    CHECK((app::picture_box(0, 0, kWide) == PictureBox{}));
}

// As the game lays them: four by four over the car's box, straight down to the ground.
template <class Ground>
std::vector<Vec3> corners_of(const Affine &car, Ground &&ground)
{
    std::vector<Vec3> all;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const Vec3 p = car.point({-2 + static_cast<float>(x) * 4 / 3, -0.9f + static_cast<float>(y) * 0.6f, 0});
            all.push_back({p.x, p.y, ground(p.x, p.y)});
        }
    return all;
}

void test_shade()
{
    const auto flat = [](float, float) { return 3.0f; };
    Affine car = core::rotation_z(0.7f);
    car.origin = {100, 50, 3.4f};
    auto laid = app::lay_shade(car, corners_of(car, flat));
    if (CHECK(laid)) {
        CHECK(close(laid->place.z, {0, 0, 1}) && close(laid->place.x, car.x) && close(laid->place.origin, {100, 50, 3}));
        CHECK(near(laid->box.low.x, -2, 1e-3) && near(laid->box.high.x, 2, 1e-3) && near(laid->box.low.y, -0.9, 1e-3) && near(laid->box.high.y, 0.9, 1e-3));
        CHECK(laid->box.low.z < -0.4f && laid->box.high.z > 0.2f);
    }
    // on a slope it lies along it, whatever the car does: here it is in the air, level
    const auto slope = [](float x, float y) { return 3 + (x - 100) * 0.3f - (y - 50) * 0.1f; };
    car.origin.z = 5;
    laid = app::lay_shade(car, corners_of(car, slope));
    if (CHECK(laid)) {
        const Vec3 normal = core::normalize(Vec3{-0.3f, 0.1f, 1});
        CHECK(close(laid->place.z, normal, 2e-3f) && near(core::dot(laid->place.x, normal), 0, 1e-3) && near(core::dot(laid->place.x, laid->place.y), 0, 1e-3));
        for (const Vec3 corner : corners_of(car, slope)) {      // each of its corners within the box, at the ground
            const Vec3 d = corner - laid->place.origin;
            CHECK(std::abs(core::dot(d, laid->place.z)) < 0.01f);
            CHECK(core::dot(d, laid->place.x) < laid->box.high.x + 0.15f && core::dot(d, laid->place.y) < laid->box.high.y + 0.15f);
        }
    }
    // the edge of a bridge: a row of corners has found the ground twenty metres below
    car.origin.z = 3.4f;
    std::vector<Vec3> edge = corners_of(car, flat);
    for (std::size_t i = 0; i < 4; ++i) edge[i].z = -17;
    laid = app::lay_shade(car, edge);
    if (CHECK(laid)) CHECK(laid->place.z.z > 0.999f && near(laid->place.origin.z, 3, 0.05));
    // on its roof
    const Affine over{car.x, -car.y, -car.z, car.origin};
    laid = app::lay_shade(over, corners_of(over, flat));
    if (CHECK(laid)) CHECK(laid->place.z.z > 0.999f && core::determinant(laid->place) > 0.99f && near(laid->box.high.y, 0.9, 1e-3));
    // on its nose
    const Affine up{{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}, {100, 50, 5}};
    CHECK(!app::lay_shade(up, corners_of(up, flat)));
    CHECK(!app::lay_shade(car, {}));
}

Affine at(float x, float y = 0, float angle = 0)
{
    Affine a = core::rotation_z(angle);
    a.origin = {x, y, 0};
    return a;
}

void test_before()
{
    CHECK(app::place_before(at(1), 1, at(2)).place == at(1) && !app::place_before(at(1), 1, at(2)).jumped);
    // it blinked: last seen two steps ago, so a step ago it was halfway
    CHECK(close(app::place_before(at(1), 2, at(2)).place.origin, {1.5f, 0, 0}));
    CHECK(app::place_before(at(1), 1, at(20)).jumped && app::place_before(at(1), 1, at(20)).place == at(20));
    CHECK(!app::place_before(at(1), 2, at(20)).jumped);                         // 9.5 m a step
    CHECK(app::place_before(at(1), 0, at(2)).jumped && app::place_before(at(1), 9, at(2)).jumped);
}

void test_cars()
{
    app::CarPlaces cars;
    CHECK(cars.drawn(7, at(0), 10).jumped);
    CHECK(cars.drawn(7, at(1), 11).previous == at(0) && !cars.drawn(7, at(1), 11).jumped && cars.drawn(7, at(1), 11).slot == 0);
    CHECK(!cars.at_several(7, 11));
    // a scene shows it elsewhere to one of the players, and to the other where it is, every other step
    for (std::uint32_t step = 12; step < 40; ++step) {
        const float x = static_cast<float>(step) - 10, scene = 500 + static_cast<float>(step) * 0.1f;
        const auto one = cars.drawn(7, at(scene), step);
        if (step > 13) CHECK(!one.jumped && near(one.previous.origin.x, scene - 0.1f, 1e-3));
        if (step % 2 == 0) {
            const auto two = cars.drawn(7, at(x), step);
            CHECK(two.slot != one.slot && !two.jumped && near(two.previous.origin.x, x - 1, 1e-3));
            CHECK(cars.drawn(7, at(scene), step).slot == one.slot);             // the mirror's view asks again
        }
        CHECK(cars.at_several(7, step));
    }
    cars.drawn(7, at(30), 40);
    cars.drawn(7, at(31), 41);
    cars.drawn(7, at(32), 42);
    CHECK(!cars.at_several(7, 42) && !cars.at_several(8, 42));
    // the showroom's floor shows one upside down at the same place
    const Affine up = at(0), down{{1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {}};
    for (std::uint32_t step = 1; step < 5; ++step) {
        const int first = cars.drawn(9, down, step).slot, second = cars.drawn(9, up, step).slot;
        CHECK(first != second && cars.drawn(9, up, step).previous == up && cars.drawn(9, down, step).previous == down);
    }
    // put back on the road far away: it goes on from there
    cars.drawn(3, at(0), 1);
    CHECK(cars.drawn(3, at(900), 2).jumped && !cars.drawn(3, at(901), 3).jumped);
    cars.forget_old(100);
    CHECK(cars.drawn(3, at(901), 101).jumped && cars.drawn(3, at(901), 101).slot == 0);
}

void test_kinds()
{
    using Place = app::KindPlaces::Place;
    const auto put = [](app::KindPlaces &kind, std::uint64_t id, std::uint32_t body, float x, std::uint32_t step) {
        Place p;
        p.id = id, p.body = body, p.at = p.local = at(x), p.step = step;
        kind.add(p);
    };
    const auto go = [](app::KindPlaces &kind, std::uint32_t body, float x, std::uint32_t step) -> std::uint64_t {
        Place *p = kind.find(body, {x, 0, 0}, step);
        if (!p) return 0;
        p->at = p->local = at(x), p->step = step;
        return p->id;
    };
    // two cones knocked past each other in a step: each stays itself, by its body
    app::KindPlaces cones;
    put(cones, 1, 100, 0, 1), put(cones, 2, 200, 2, 1);
    CHECK(go(cones, 100, 1.6f, 2) == 1 && go(cones, 200, 0.4f, 2) == 2);
    CHECK(go(cones, 200, -1, 3) == 2 && go(cones, 100, 7, 3) == 1);              // faster than three metres a step
    // a new cone comes where a known one was: it is not that one
    app::KindPlaces more;
    put(more, 1, 100, 0, 1);
    CHECK(go(more, 100, 0.5f, 2) == 1);
    CHECK(go(more, 300, 0.6f, 3) == 0 && go(more, 100, 1, 3) == 1);
    // bodies made anew each step: by the places
    app::KindPlaces nameless;
    put(nameless, 1, 1000, 0, 1), put(nameless, 2, 1001, 5, 1);
    CHECK(go(nameless, 1002, 5.2f, 2) == 2 && go(nameless, 1003, 0.2f, 2) == 1);
    CHECK(go(nameless, 1004, 40, 3) == 0);
    // one body for several things (a car's left wheel and its right one)
    app::KindPlaces wheels;
    put(wheels, 1, 50, -1, 1), put(wheels, 2, 50, 1, 1);
    CHECK(go(wheels, 50, 1, 2) == 2 && go(wheels, 50, -1, 2) == 1);
    CHECK(go(wheels, 50, 1, 3) == 2 && go(wheels, 50, 9, 3) == 0);
    // the only one of its body, but farther than anything goes: it was put there, or is another one
    app::KindPlaces far;
    put(far, 1, 100, 0, 1);
    CHECK(go(far, 100, 40, 2) == 0 && go(far, 100, 40, 5) == 1);
    // gone for some steps it is known, for many it is not
    app::KindPlaces gone;
    put(gone, 1, 100, 0, 1);
    CHECK(go(gone, 100, 0, 5) == 1 && !gone.empty_at(9) && go(gone, 100, 0, 30) == 0 && gone.empty_at(30));
}

void test_strips()
{
    app::StripPlaces line;
    const auto strip = [](float x) { return std::vector<Vec3>{{x, 0, 0}, {x, 1, 0}, {x + 1, 0, 0}}; };
    line.begin_step();
    CHECK(line.before(1, strip(0)) == strip(0) && line.before(1, strip(10)) == strip(10));
    line.begin_step();
    CHECK(line.before(1, strip(2)) == strip(0) && line.before(1, strip(12)) == strip(10));      // each from its own
    CHECK(line.before(1, strip(22)) == strip(22) && line.before(2, strip(2)) == strip(2));      // one more, and one of another picture
    line.begin_step();
    CHECK(line.before(1, strip(300)) == strip(300));    // it begins anew
    const std::vector<Vec3> longer{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
    CHECK(line.before(1, longer) == longer);
    line.begin_step();
    line.begin_step();
    CHECK(line.before(1, strip(301)) == strip(301));    // it was not there in the step before
}

// A player's view: the next picture of the same one, or another view's.
void test_eyes()
{
    const auto eye = [](std::uint32_t camera, int seat, float x, float fov_y, float turn = 0) {
        world::Camera c;
        c.position = {x, 0, 1.5f}, c.forward = {std::cos(turn), std::sin(turn), 0}, c.fov_y = fov_y;
        return app::Eye{camera, seat, c};
    };
    constexpr int kBumper = 0, kBehind = 1, kCockpit = 3, kHood = 4;
    CHECK(app::goes_on(eye(1, kBehind, 0, 1), eye(1, kBehind, 1.5f, 1.02f, 0.1f)));
    // the player's key: the same camera takes another place on the car, however near and with however like a lens
    CHECK(!app::goes_on(eye(1, kBehind, 0, 1.103f), eye(1, kCockpit, 5.5f, 1.287f)));           // Field of View: Wide
    CHECK(!app::goes_on(eye(1, kCockpit, 0, 1.287f), eye(1, kHood, 0.9f, 1.265f)) && !app::goes_on(eye(1, kHood, 0, 0.99f), eye(1, kBumper, 1.2f, 0.99f)));
    CHECK(!app::goes_on(eye(1, kBehind, 0, 1), eye(2, kBehind, 0, 1)));                         // another camera
    // one and the same is put elsewhere, turned round, given another lens
    CHECK(!app::goes_on(eye(1, kBehind, 0, 1), eye(1, kBehind, 10, 1)));
    CHECK(!app::goes_on(eye(1, kBehind, 0, 1), eye(1, kBehind, 1, 1, 0.8f)) && !app::goes_on(eye(1, kBehind, 0, 1), eye(1, kBehind, 1, 1.25f)));
    // Before a race one camera after another looks at the car, and then the player's own does: each is a view of its own, however near.
    const auto moved_by = [&](std::uint32_t mover, float x, bool made = false, bool zone = false) {
        app::Eye e = eye(1, kBehind, x, 1);
        e.mover = mover, e.new_mover = made, e.takes_over = zone;
        return e;
    };
    CHECK(app::goes_on(moved_by(7, 0), moved_by(7, 1)));
    CHECK(!app::goes_on(moved_by(7, 0), moved_by(8, 3)) && !app::goes_on(moved_by(7, 0), moved_by(7, 3, true)));             // the second where the first one lay
    CHECK(app::goes_on(moved_by(7, 0), moved_by(9, 1, true, true)) && app::goes_on(moved_by(9, 0, false, true), moved_by(7, 1)));     // a zone's, there and back
    CHECK(!app::goes_on(moved_by(7, 0), moved_by(9, 20, true, true)));
}

// The letters of a text and the marks of the map between two steps.
void test_squares()
{
    using app::Square;
    const auto square = [](float x, float y, float w, float h, core::Vec2 low, core::Vec2 high) {
        return Square{render::QuadCorner{{x, y}, low, {1, 1, 1, 1}}, render::QuadCorner{{x + w, y}, {high.x, low.y}, {1, 1, 1, 1}}, render::QuadCorner{{x, y + h}, {low.x, high.y}, {1, 1, 1, 1}},
                      render::QuadCorner{{x + w, y + h}, high, {1, 1, 1, 1}}};
    };
    const auto one = [](const Square &before, const Square &now) { return app::squares_before(std::span(&before, 1), std::span(&now, 1), 1).front(); };
    const auto lies = [](const Square &s, float x, float y) { return near(s[0].position.x, x, 1e-3) && near(s[0].position.y, y, 1e-3); };
    const auto shows = [](const Square &s, core::Vec2 low, core::Vec2 high) {
        return near(s[0].uv.x, low.x, 1e-4) && near(s[0].uv.y, low.y, 1e-4) && near(s[3].uv.x, high.x, 1e-4) && near(s[3].uv.y, high.y, 1e-4);
    };
    constexpr core::Vec2 kOneLow{0.1f, 0.1f}, kOneHigh{0.14f, 0.2f}, kTwoLow{0.5f, 0.1f}, kTwoHigh{0.6f, 0.2f}, kThreeLow{0.7f, 0.1f}, kThreeHigh{0.8f, 0.2f};

    const app::SquareBefore slid = one(square(10, 10, 10, 20, kTwoLow, kTwoHigh), square(14, 10, 10, 20, kTwoLow, kTwoHigh));
    CHECK(!slid.cut && lies(slid.corners, 10, 10) && shows(slid.corners, kTwoLow, kTwoHigh));

    // A mark that turns past a quarter: the game begins with another of its corners. It lies where it lay, corner by corner of its picture.
    Square before = square(-5, -5, 10, 10, {0, 0}, {1, 1}), now;
    constexpr std::size_t kRound[4] = {0, 1, 3, 2};
    for (std::size_t k = 0; k < 4; ++k) {
        now[kRound[k]] = before[kRound[(k + 1) % 4]];
        const core::Vec2 p = now[kRound[k]].position;
        now[kRound[k]].position = {p.x * std::cos(0.1f) - p.y * std::sin(0.1f), p.x * std::sin(0.1f) + p.y * std::cos(0.1f)};
    }
    const app::SquareBefore turned = one(before, now);
    float went = 0;
    for (std::size_t k = 0; k < 4; ++k) {
        went = std::max(went, core::length(turned.corners[k].position - now[k].position));
        CHECK(near(turned.corners[k].uv.x, now[k].uv.x, 1e-4) && near(turned.corners[k].uv.y, now[k].uv.y, 1e-4));
    }
    CHECK(!turned.cut && went < 0.8f);                  // a tenth of a radian at 7 from the middle; as they come it would be 10 and more

    // Another digit as wide as the last one is there at once, in its place; a "1" that becomes a "2" does not grow into it.
    const app::SquareBefore as_wide = one(square(10, 10, 10, 20, kTwoLow, kTwoHigh), square(10, 10, 10, 20, kThreeLow, kThreeHigh));
    CHECK(!as_wide.cut && lies(as_wide.corners, 10, 10) && shows(as_wide.corners, kThreeLow, kThreeHigh));
    const Square wide = square(10, 10, 10, 20, kTwoLow, kTwoHigh);
    const app::SquareBefore wider = one(square(16, 10, 4, 20, kOneLow, kOneHigh), wide);
    CHECK(!wider.cut && lies(wider.corners, 10, 10) && near(wider.corners[3].position.x, 20, 1e-3) && shows(wider.corners, kTwoLow, kTwoHigh));

    // The same in a line that moves: it moves with the others.
    const std::array<Square, 2> line_before{square(100, 0, 10, 20, kThreeLow, kThreeHigh), square(112, 0, 4, 20, kOneLow, kOneHigh)};
    const std::array<Square, 2> line_now{square(106, 0, 10, 20, kThreeLow, kThreeHigh), square(118, 0, 10, 20, kTwoLow, kTwoHigh)};
    const std::vector<app::SquareBefore> line = app::squares_before(line_before, line_now, 1);
    CHECK(line.size() == 2 && lies(line[0].corners, 100, 0) && lies(line[1].corners, 112, 0) && near(line[1].corners[3].position.x, 122, 1e-3));

    // A letter that comes out from behind the edge of its window: the edge stands, and there is more of the letter with every picture.
    const Square half = square(50, 0, 5, 20, {0.55f, 0.1f}, {0.6f, 0.2f}), more = square(50, 0, 8, 20, {0.52f, 0.1f}, {0.6f, 0.2f});
    const app::SquareBefore out = one(half, more);
    CHECK(out.cut && lies(out.corners, 50, 0) && near(out.corners[3].position.x, 55, 1e-3) && shows(out.corners, {0.55f, 0.1f}, {0.6f, 0.2f}));

    // what is made whole whatever its picture has is so at once
    Square plain = square(0, 0, 10, 10, {}, {}), whole = plain;
    for (render::QuadCorner &c : whole) c.colour.w = 2000;
    CHECK(one(plain, whole).corners[0].colour.w == 2000);
}

// A text that comes in from beyond the screen's edge: the game draws only those of its letters that are there, so with each step there are more.
void test_letters_come_in()
{
    using app::Square;
    const auto letter = [](float x, float wide, float u) {
        return Square{render::QuadCorner{{x, 0}, {u, 0.1f}, {1, 1, 1, 1}}, render::QuadCorner{{x + wide, 0}, {u + wide / 100, 0.1f}, {1, 1, 1, 1}}, render::QuadCorner{{x, 20}, {u, 0.2f}, {1, 1, 1, 1}},
                      render::QuadCorner{{x + wide, 20}, {u + wide / 100, 0.2f}, {1, 1, 1, 1}}};
    };
    using Numbers = std::vector<unsigned>;
    const std::vector<Square> two{letter(100, 10, 0.1f), letter(112, 10, 0.3f)};
    const std::vector<Square> three{letter(70, 10, 0.1f), letter(82, 10, 0.3f), letter(94, 10, 0.5f)};
    CHECK(app::same_pieces(Numbers{0, 1}, two, Numbers{0, 1, 2}, three, 1) == (std::vector<int>{0, 1, -1}));
    CHECK(app::same_pieces(Numbers{0, 1, 2}, three, Numbers{0, 1}, two, 1) == (std::vector<int>{0, 1}));                  // and out over it
    CHECK(app::same_pieces(Numbers{2, 1, 0}, std::vector<Square>{three[2], three[1], three[0]}, Numbers{1, 0}, std::vector<Square>{two[1], two[0]}, 1) == (std::vector<int>{1, 2}));

    // the last of them, half of it behind the edge in the step before
    const std::vector<Square> half{letter(100, 10, 0.1f), letter(112, 5, 0.3f)};
    CHECK(app::same_pieces(Numbers{0, 1}, half, Numbers{0, 1, 2}, three, 1) == (std::vector<int>{0, 1, -1}));

    // another word in the same place, longer or shorter than the last one: it is there at once
    const std::vector<Square> other{letter(100, 10, 0.1f), letter(112, 8, 0.7f), letter(122, 10, 0.5f)};
    CHECK(app::same_pieces(Numbers{0, 1}, two, Numbers{0, 1, 2}, other, 1).empty());
    CHECK(app::same_pieces(Numbers{0, 1}, two, Numbers{2, 3}, two, 1).empty());
    // as many letters: a digit of a clock changes, and the line is the same line
    CHECK(app::same_pieces(Numbers{0, 1}, two, Numbers{0, 1}, std::vector<Square>{two[0], letter(112, 8, 0.7f)}, 1) == (std::vector<int>{0, 1}));
}

} // namespace

void test_places()
{
    test_focus();
    test_box();
    test_shade();
    test_before();
    test_cars();
    test_kinds();
    test_strips();
    test_eyes();
    test_squares();
    test_letters_come_in();
}
