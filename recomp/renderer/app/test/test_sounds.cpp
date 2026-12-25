#include <cmath>
#include <vector>

#include "app/sounds.h"
#include "app/test/made_up.h"
#include "app/test/parts.h"
#include "core/testing.h"

namespace {

world::Sample tone(const char *name, bool loops)
{
    world::Sample s;
    s.name = name;
    s.rate = 22050;
    for (int i = 0; i < 22050; ++i) s.left.push_back(static_cast<std::int16_t>(std::lround(12000 * std::sin(i * 0.2))));
    s.loops = loops;
    s.loop_end = loops ? 22050 : 0;
    return s;
}

world::SoundArea square(float low, float high) { return {{{low, low}, {high, low}, {high, high}, {low, high}}, {0, 1, 2, 0, 2, 3}}; }

struct Heard {
    float left = 0, right = 0;                          // the loudest
};
Heard listen(audio::Mixer &mixer, app::Surroundings &around, core::Vec3 ear, core::Vec3 forward, double seconds)
{
    Heard heard;
    std::vector<float> block(800 * 2);                  // a sixtieth of a second
    for (int i = 0; i < static_cast<int>(seconds * 60); ++i) {
        around.step(ear, forward, 1.0 / 60);
        mixer.render(block);
        if (i < 6) continue;                            // what still fades
        for (std::size_t s = 0; s < block.size(); s += 2) heard.left = std::max(heard.left, std::abs(block[s])), heard.right = std::max(heard.right, std::abs(block[s + 1]));
    }
    return heard;
}

} // namespace

void test_sounds()
{
    CHECK(square(0, 10).holds({3, 7}) && square(0, 10).holds({7, 3}) && !square(0, 10).holds({11, 3}) && !world::SoundArea().holds({0, 0}));

    auto mixer = audio::Mixer::create({});
    CHECK(mixer.ok());
    if (!mixer) return;
    audio::Mixer &m = **mixer;
    const audio::BankId bank = m.add_bank({"PLACE", {tone("Falls", true), tone("Bird", false)}});
    world::Soundscape scape;
    world::LoopingAmbient falls;
    falls.sample = "Falls";
    falls.has_source = falls.in_ball = true;
    falls.source = {0, 0};
    falls.ball_radius = 100;
    scape.loops = {falls};
    const app::GroundMap ground(made_up::oval());
    {
        app::Surroundings around(m, bank, scape, ground);
        const Heard far = listen(m, around, {150, 0, 1}, {1, 0, 0}, 0.5), middle = listen(m, around, {-40, 0, 1}, {1, 0, 0}, 0.5), near = listen(m, around, {-5, 0, 1}, {1, 0, 0}, 0.5);
        CHECK(far.left == 0 && middle.left > 0.001f && near.left > middle.left * 1.5f);
        const Heard on_the_left = listen(m, around, {-20, 0, 1}, {0, -1, 0}, 0.5), on_the_right = listen(m, around, {-20, 0, 1}, {0, 1, 0}, 0.5);
        CHECK(on_the_left.left > on_the_left.right && on_the_right.right > on_the_right.left);
        CHECK(listen(m, around, {150, 0, 1}, {1, 0, 0}, 0.5).left == 0);
    }
    scape.loops.clear();
    world::OneShotAmbient bird;
    bird.sample = "Bird";
    bird.period = 2;
    bird.area = square(-10, 10);
    scape.one_shots = {bird};
    app::Surroundings around(m, bank, scape, ground);
    CHECK(listen(m, around, {20, 0, 1}, {1, 0, 0}, 0.5).left == 0);
    CHECK(listen(m, around, {0, 0, 1}, {1, 0, 0}, 0.5).left > 0.001f);       // at once
    listen(m, around, {0, 0, 1}, {1, 0, 0}, 0.7);
    CHECK(m.state().voices == 0);                       // it was one second long
    listen(m, around, {0, 0, 1}, {1, 0, 0}, 1);
    CHECK(m.state().voices == 1);                       // and again
}
