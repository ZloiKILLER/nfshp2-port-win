#include "audio/room.h"
#include "audio/sides.h"
#include "audio/test/sounds_for_tests.h"

namespace audio::test {
namespace {

void places()
{
    auto mixer = std::move(*Mixer::create({}));
    const BankId bank = mixer->add_bank({"TEST", {sample("TONE", tone(1000, 24000, 2400), 24000, true)}});
    const auto tone_at = [&](const SoundPlace &place, double hertz) {
        const VoiceId v = mixer->play({.sample = {bank, 0}, .place = place});
        const Heard h = hear(*mixer, 0.3);
        mixer->stop(v, 0);
        hear(*mixer, 0.05);
        return core::Vec2{static_cast<float>(height_of(h.left, hertz, 0.1, 0.3) * 2), static_cast<float>(height_of(h.right, hertz, 0.1, 0.3) * 2)};
    };
    // the listener looks along y; its left is -x
    const Listener ear{.position = {100, 50, 0}, .forward = {0, 1, 0}, .velocity = {0, 20, 0}};
    mixer->set_listeners(std::span(&ear, 1));
    SoundPlace place{.position = {100, 53, 0}, .full_volume_within = 5, .silent_beyond = 50};
    core::Vec2 v = tone_at(place, 1000);
    CHECK(near(v.x, 0.711, 0.02) && near(v.y, 0.711, 0.02));
    place.position = {90, 50, 0};                       // ten metres to the left
    v = tone_at(place, 1000);
    CHECK(near(v.x, (0.5 - 0.1) / 0.9, 0.02) && v.y < 0.01f);
    place.position = {160, 50, 0};
    v = tone_at(place, 1000);
    CHECK(v.x < 0.001f && v.y < 0.001f);
    place = {.position = {100, 54, 0}, .velocity = {0, -15, 0}, .doppler = 1};          // they come closer at 35 m/s
    CHECK(tone_at(place, 1100).x > 0.68f && tone_at(place, 1000).x < 0.02f);

    const Listener ears[2] = {ear, {.position = {155, 50, 0}, .forward = {0, 1, 0}}};   // the second player is near the far sound
    mixer->set_listeners(ears);
    place = {.position = {158, 50, 0}, .full_volume_within = 5, .silent_beyond = 50};
    CHECK(tone_at(place, 1000).y > 0.95f);

    // a sound is loud, falls evenly in 1 / distance and is gone where it should be
    place = {.position = {0, 0, 0}, .full_volume_within = 10, .silent_beyond = 100};
    float before = 2;
    for (float d = 0; d <= 120; d += 1) {
        const Listener l{.position = {d, 0, 0}};
        const float now = hear_place(place, std::span(&l, 1)).volume;
        CHECK(now <= before && (d > 10 || now == 1) && (d < 100 || now == 0) && before - now < 0.12f + (d == 0 ? 2.0f : 0.0f));
        before = now;
    }
    CHECK(hear_place(place, {}).volume == 0);
}

void balance()
{
    CHECK(near(sides_for_pan(-1).left, 1) && near(sides_for_pan(-1).right, 0) && near(sides_for_pan(1).left, 0) && near(sides_for_pan(1).right, 1));
    Sides before = sides_for_pan(-1);
    for (int i = -999; i <= 1000; ++i) {                // it goes over evenly: no steps, never back
        const Sides now = sides_for_pan(static_cast<float>(i) / 1000);
        CHECK(now.left <= before.left && before.left - now.left < 0.002f && now.right >= before.right && now.right - before.right < 0.002f);
        if (std::abs(i) < 700) CHECK(near(now.left * now.left + now.right * now.right, 1, 0.001));
        before = now;
    }
}

void rooms()
{
    // every room answers a short beep, dies away and never grows
    for (int k = 0; k <= static_cast<int>(ReverbKind::pipe); ++k) {
        const Reverb reverb{static_cast<ReverbKind>(k), 1.0f, 0.1f, 0.5f};
        auto mixer = std::move(*Mixer::create({}));
        const BankId bank = mixer->add_bank({"TEST", {sample("BEEP", tone(1000, 24000, 1200))}});
        mixer->set_reverb(reverb);
        mixer->play({.sample = {bank, 0}, .reverb = 1.0f});
        const Heard h = hear(*mixer, 6);
        const double answer = std::max(loudest(h.left, 0.06, 1), loudest(h.right, 0.06, 1)), end = std::max(loudest(h.left, 5.5), loudest(h.right, 5.5));
        if (reverb.kind == ReverbKind::none) CHECK(answer == 0);
        else CHECK(answer > 0.01 && answer < 1 && end < answer * 0.05);      // a pipe rings on its own notes
        mixer->play({.sample = {bank, 0}});             // a sound that sends nothing there
        if (reverb.kind == ReverbKind::hall) CHECK(loudest(hear(*mixer, 0.5).left, 0.06) < 0.002);
    }

    // the echo comes when it should, each time half as loud, and stays on its side
    auto mixer = std::move(*Mixer::create({}));
    const BankId bank = mixer->add_bank({"TEST", {sample("BEEP", tone(1000, 24000, 480))}});
    mixer->set_reverb({ReverbKind::echo, 1.0f, 0.2f, 0.5f});
    mixer->play({.sample = {bank, 0}, .pan = -1.0f, .reverb = 1.0f});
    const Heard h = hear(*mixer, 1);
    CHECK(loudest(h.left, 0.03, 0.195) < 0.002 && loudest(h.left, 0.2, 0.22) > 0.1 && loudest(h.left, 0.23, 0.39) < 0.002 && loudest(h.right) < 0.002);
    CHECK(near(loudest(h.left, 0.4, 0.42) / loudest(h.left, 0.2, 0.22), 0.5, 0.05));

    // from one room to another and back while it rings: no click
    const BankId flat = mixer->add_bank({"FLAT", {sample("TONE", tone(200, 24000, 2400), 24000, true)}});
    mixer->set_reverb({ReverbKind::hall, 1.0f});
    mixer->play({.sample = {flat, 0}, .volume = 0.0f, .reverb = 1.0f});
    mixer->play({.sample = {flat, 0}, .reverb = 1.0f});
    const double steady = steepest(hear(*mixer, 2).left);
    mixer->set_reverb({ReverbKind::space, 0.8f}, 0.2f);
    Heard change = hear(*mixer, 0.4);
    CHECK(steepest(change.left) < steady * 1.5);
    mixer->set_reverb({});
    change = hear(*mixer, 0.4);
    CHECK(steepest(change.left) < steady * 1.5);
}

} // namespace

void test_places()
{
    places();
    balance();
    rooms();
}

} // namespace audio::test
