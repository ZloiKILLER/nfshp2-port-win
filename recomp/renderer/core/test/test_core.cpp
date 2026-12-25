#include <algorithm>
#include <array>
#include <atomic>
#include <random>
#include <string_view>

#include "core/bytes.h"
#include "core/deflate.h"
#include "core/files.h"
#include "core/geometry.h"
#include "core/image.h"
#include "core/jobs.h"
#include "core/math.h"
#include "core/name.h"
#include "core/pace.h"
#include "core/slot_map.h"
#include "core/testing.h"

using core::testing::near;

namespace {

bool near3(core::Vec3 a, core::Vec3 b, double by = 1e-4) { return core::testing::near(core::length(a - b), 0, by); }

void maths()
{
    using namespace core;
    const Affine a = translation({1, 2, 3}) * rotation_z(kPi / 2);
    CHECK(near3(a.point({1, 0, 0}), {1, 3, 3}));                        // x turns to y: left of forward
    CHECK(near3(rotation_y(kPi / 2).point({1, 0, 0}), {0, 0, -1}));
    CHECK(near3(rotation_x(kPi / 2).point({0, 1, 0}), {0, 0, 1}));
    CHECK(near(determinant(a), 1));
    const Affine b = translation({4, -1, 2}) * rotation_x(0.7f) * rotation_y(-0.3f);
    CHECK(near3((a * b).point({3, 1, -2}), a.point(b.point({3, 1, -2}))));
    CHECK(near3(inverse(b).point(b.point({3, 1, -2})), {3, 1, -2}));
    const Vec4 p = (to_mat4(a) * to_mat4(b)) * Vec4{3, 1, -2, 1};
    CHECK(near3(xyz(p), (a * b).point({3, 1, -2})) && near(p.w, 1));
    const Affine stretched = translation({5, 6, 7}) * rotation_z(0.7f) * Affine{{0.9f, 0, 0}, {0, 1.7f, 0}, {0, 0, 2}, {}};
    CHECK(near3(turn_of(stretched).direction({1, 2, 3}), rotation_z(0.7f).direction({1, 2, 3})) && near3(turn_of(stretched).origin, {}));
    const Affine half = between(rotation_z(0), rotation_z(1), 0.5f);
    CHECK(near3(half.x, rotation_z(0.5f).x) && near(length(half.y), 1));
    CHECK(between(a, b, 0) == a && between(a, b, 1) == b);
    CHECK(safe_divide(1, 0) > 1e38f && safe_divide(-1, 0) < -1e38f && safe_divide(0, 0) == 0);
    CHECK(to_int(-1.9f) == -1 && to_int(1e20f) == 2147483647 && to_int(-1e20f) == -2147483647 - 1 && to_int(std::nanf("")) == 0);
    CHECK(quick_power(1, 8, 1.5f) == 1.5f && quick_power(0.5f, 3) == 0.125f && quick_power(0.25f, 1.5f) == 0.125f && quick_power(0.7f, 0, 2.5f) == 2.5f);
    CHECK(quick_power(0.75f, 8) == 0.25f * 0.25f);            // a true power: 0.1001
    CHECK(quick_power(0.5f, 8, 0) == 0 && quick_power(0.1f, 60) == 0);
    for (int i = 11; i <= 100; ++i) {                   // it never falls towards the light and never passes the true one
        const float x = static_cast<float>(i) / 100, before = static_cast<float>(i - 1) / 100;
        CHECK(quick_power(x, 5, 2) >= quick_power(before, 5, 2) && quick_power(x, 5) <= std::pow(x, 5.0f) * 1.0001f);
    }
    Aabb box;
    CHECK(box.empty());
    box.add({-1, -2, -3});
    box.add({1, 2, 3});
    const Aabb turned = transformed(box, rotation_z(kPi / 2));
    CHECK(near3(turned.high, {2, 1, 3}));
}

void names()
{
    static_assert(core::name_hash("") == core::NameHash{0xffffffffu});
    static_assert(core::name_hash("A") == core::NameHash{0xffffffffu * 33u + 65u});
    CHECK(core::name_hash("AB").value == (0xffffffffu * 33u + 65u) * 33u + 66u);
}

void slots()
{
    core::SlotMap<int, struct Tag> map;
    const auto a = map.insert(1), b = map.insert(2);
    CHECK(map.find(a) && *map.find(a) == 1 && map.size() == 2);
    CHECK(map.remove(a) && !map.find(a) && !map.remove(a));
    const auto c = map.insert(3);
    CHECK(c.index == a.index && !map.find(a) && *map.find(c) == 3 && *map.find(b) == 2);
    map.clear();
    CHECK(map.size() == 0 && !map.find(b) && !map.find(c));
    const auto d = map.insert(4);
    CHECK(!map.find(b) && !map.find(c) && *map.find(d) == 4 && !map.find({}));
}

void jobs()
{
    core::JobPool pool(3);
    std::vector<int> hits(10007);
    for (int round = 0; round < 200; ++round)
        pool.parallel_for(hits.size(), 64, [&](std::size_t from, std::size_t to) {
            for (std::size_t i = from; i < to; ++i) ++hits[i];
        });
    CHECK(std::all_of(hits.begin(), hits.end(), [](int n) { return n == 200; }));
    std::atomic<int> inner = 0;
    pool.parallel_for(8, 1, [&](std::size_t, std::size_t) { pool.parallel_for(10, 3, [&](std::size_t f, std::size_t t) { inner += static_cast<int>(t - f); }); });
    CHECK(inner == 80);
    std::atomic<int> posted = 0;
    for (int i = 0; i < 100; ++i) pool.post([&] { ++posted; });
    pool.wait_idle();
    CHECK(posted == 100);
}

void packing()
{
    const std::string_view text = "123456789";
    CHECK(core::crc32(std::as_bytes(std::span(text))) == 0xcbf43926u);
    std::mt19937 random(7);
    for (std::size_t size : {0u, 1u, 3u, 300u, 70000u}) {
        core::Bytes plain(size);
        for (std::byte &b : plain) b = static_cast<std::byte>(random() % 4 ? 5 : random() & 255);
        const core::Bytes packed = core::zlib_pack(plain);
        const auto back = core::zlib_unpack(packed, size);
        CHECK(back.ok() && *back == plain);
        CHECK(size < 1000 || packed.size() < size);
        if (size == 70000u) {
            CHECK(!core::zlib_unpack(packed, size - 1).ok());
            CHECK(!core::zlib_unpack(std::span(packed).first(packed.size() / 2), size).ok());
        }
    }
    core::Image image{37, 21, std::vector<std::uint8_t>(37 * 21 * 4)};
    for (std::uint8_t &v : image.rgba) v = static_cast<std::uint8_t>(random() & 255);
    const core::Bytes png = core::encode_png(image, true);
    const auto same = core::decode_png(png);
    CHECK(same.ok() && same->width == 37 && same->height == 21 && same->rgba == image.rgba);
    CHECK(!core::decode_png(std::span(png).first(200)).ok());
}

void files()
{
    const std::filesystem::path folder = std::filesystem::path(TEST_OUTPUT) / "files";
    std::filesystem::create_directories(folder / "Sub");
    const std::string_view text = "hello there";
    CHECK(core::write_file(folder / "Sub" / "One.TXT", std::as_bytes(std::span(text))));
    CHECK(core::write_file(folder / "Sub" / "One.TXT", std::as_bytes(std::span(text))));
    const core::FileTree tree(folder);
    CHECK(tree.has("sub/one.txt") && !tree.has("sub/two.txt") && !tree.has("../files/Sub/none"));
    const auto bytes = tree.read("SUB/ONE.txt");
    CHECK(bytes.ok() && bytes->size() == text.size());
    CHECK(tree.list("Sub", ".txt").size() == 1 && tree.list("none").empty());
    const auto reader = tree.open("Sub/One.TXT");
    std::array<std::byte, 20> into{};
    CHECK(reader && reader->size() == 11 && reader->read(6, into) == 5 && into[0] == std::byte{'t'} && reader->read(50, into) == 0);
    CHECK(core::read_at<std::uint16_t>(into, 19) == std::nullopt && core::read_at<std::uint16_t>(into, 18).has_value());
}

// Sixty steps a second, each ready up to 4 ms late, on screens of many rates: from picture to picture a thing has to move by the same way.
void pacing()
{
    std::mt19937 random(3);
    auto late = [&](double most) { return most * static_cast<double>(random() % 1000) / 1000; };
    for (const double rate : {75.0, 120.0, 143.86, 144.0, 165.0, 240.0, 360.0}) {
        core::StepClock steps;
        std::vector<std::pair<double, double>> given;       // when a step is ready, when it begins to be shown
        for (int i = 0; i < 1200; ++i) {
            const double ready = 1000 + i / 59.94 + late(0.004);
            given.emplace_back(ready, steps.begin(ready, 1.0 / 60));
        }
        core::PictureClock pictures;
        std::vector<double> ways;
        std::size_t next = 0;
        double before = 0, longest = 0;
        for (int k = 0; next < given.size(); ++k) {
            const double now = 1000 + k / rate + late(0.0006), shown = pictures.next(now);
            while (next < given.size() && given[next].first <= now && given[next].second <= shown) ++next;
            if (next == 0) continue;
            const double at = static_cast<double>(next) + std::clamp((shown - given[next - 1].second) * 60, 0.0, 1.0);
            if (k > rate * 5) {
                ways.push_back((at - before) * rate / 59.94);
                longest = std::max(longest, now - given[next - 1].first);
            }
            before = at;
        }
        std::sort(ways.begin(), ways.end());
        const double low = ways[ways.size() / 20], high = ways[ways.size() * 19 / 20];
        std::printf("%.2f pictures a second: a picture's way %.2f..%.2f of the even one, at most %.2f; a step stays %.1f ms\n", rate, low, high, ways.back(), longest * 1000);
        CHECK(low > 0.95 && high < 1.05 && ways.front() > 0.85 && ways.back() < 1.15);
        CHECK(longest < 0.03);                              // and nothing is shown much later than it was
    }
    core::StepClock steps;                                  // a stop, and it goes on at once
    steps.begin(10, 1.0 / 60);
    CHECK(core::testing::near(steps.begin(15, 1.0 / 60), 15, 0.005));
    core::PictureClock pictures;
    for (int k = 0; k < 100; ++k) (void)pictures.next(10 + k / 144.0);
    CHECK(core::testing::near(pictures.next(20), 20, 1e-6));
}

// A world that is too slow for sixty steps a second: its steps last longer, all alike as in a replay of such a race, or one field now and two
// then. The pictures between two steps go over the whole of the time, and none shows the same as the one before.
void slow_pacing()
{
    struct Slow {
        const char *name;
        double step, share_of_double;       // seconds, and how many of the steps last twice as long
        double fresh;                       // at least so many of the pictures show something new
        double behind;                      // seconds a step's own picture comes after the step, at most, on the mean
    };
    for (const Slow &slow : {Slow{"all of 16.7 ms", 1.0 / 60, 0, 0.99, 0.0215}, Slow{"all of 18.5 ms", 0.0185, 0, 0.99, 0.03}, Slow{"all of 22.5 ms", 0.0225, 0, 0.99, 0.03},
                             Slow{"all of 25 ms", 0.025, 0, 0.99, 0.032}, Slow{"a tenth of them double", 1.0 / 60, 0.1, 0.9, 0.032}, Slow{"a third of them double", 1.0 / 60, 0.35, 0.88, 0.036}}) {
        for (const double rate : {120.0, 144.0}) {
            std::mt19937 random(5);
            auto part_of = [&](double most) { return most * static_cast<double>(random() % 1000) / 1000; };
            struct Step {
                double ready = 0, begin = 0, length = 0;
            };
            core::StepClock steps;
            std::vector<Step> given;
            double time = 1000, most_ahead = 0;
            for (int i = 0; i < 2400; ++i) {
                time += part_of(1) < slow.share_of_double ? 2 * slow.step : slow.step;
                const double ready = time + part_of(0.001), begin = steps.begin(ready, 1.0 / 60);
                given.push_back({ready, begin, steps.length()});
                most_ahead = std::max(most_ahead, begin - ready);
            }
            core::PictureClock pictures;
            std::size_t next = 0;
            double before = 0, behind = 0;
            int all = 0, fresh = 0, back = 0;
            for (int k = 0; next < given.size(); ++k) {
                const double now = 1000 + k / rate + part_of(0.0006), shown = pictures.next(now);
                while (next < given.size() && given[next].ready <= now && given[next].begin <= shown) ++next;
                if (next == 0) continue;
                const Step &step = given[next - 1];
                const double part = std::clamp((shown - step.begin) / step.length, 0.0, 1.0), at = static_cast<double>(next) + part;
                if (k > rate * 3) ++all, fresh += at > before + 1e-6, back += at < before - 1e-6, behind += now - step.ready + (1 - part) * step.length;
                before = at;
            }
            std::printf("steps, %s, %.0f pictures a second: %.0f of them new, %.1f ms behind\n", slow.name, rate, rate * fresh / all, 1000 * behind / all);
            CHECK(fresh >= slow.fresh * all && back == 0);
            CHECK(behind < slow.behind * all);
            CHECK(most_ahead < 0.045);                      // a step that waits longer would hold up the game (three may wait)
        }
    }
    // After one long wait, and after a race at thirty, the length is a field again at once or in a moment.
    core::StepClock steps;
    double time = 10;
    for (int i = 0; i < 60; ++i) (void)steps.begin(time += 1.0 / 60, 1.0 / 60);
    CHECK(steps.length() == 1.0 / 60);
    (void)steps.begin(time += 0.6, 1.0 / 60);
    CHECK(steps.length() == 1.0 / 60);
    (void)steps.begin(time += 0.09, 1.0 / 60);
    for (int i = 0; i < 12; ++i) (void)steps.begin(time += 1.0 / 60, 1.0 / 60);
    CHECK(steps.length() == 1.0 / 60);
    for (int i = 0; i < 60; ++i) (void)steps.begin(time += 1.0 / 30, 1.0 / 30);
    CHECK(steps.length() == 1.0 / 30);
    (void)steps.begin(time += 1.0 / 60, 1.0 / 60);
    CHECK(steps.length() == 1.0 / 60);
}

} // namespace

int main()
{
    maths();
    names();
    slots();
    jobs();
    packing();
    files();
    pacing();
    slow_pacing();
    return core::testing::failures("core");
}
