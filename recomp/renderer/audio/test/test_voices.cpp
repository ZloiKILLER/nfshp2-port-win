#include "audio/test/sounds_for_tests.h"

namespace audio::test {
namespace {

constexpr double kMiddle = 0.7071;                      // of each side for a sound in the middle

struct Stand {
    std::unique_ptr<Mixer> mixer;
    BankId bank;
    explicit Stand(std::vector<world::Sample> samples, MixerSetup setup = {}) : mixer(std::move(*Mixer::create(setup)))
    {
        bank = mixer->add_bank({"TEST", std::move(samples)});
    }
};

std::vector<std::int16_t> flat(std::size_t samples, int level = 16384) { return std::vector<std::int16_t>(samples, static_cast<std::int16_t>(level)); }

void pitch_and_loops()
{
    // 100 whole waves of 1000 Hz, going round and round
    Stand s({sample("TONE", tone(1000, 24000, 2400), 24000, true)});
    const VoiceId v = s.mixer->play(PlayRequest{.sample = {s.bank, 0}});
    Heard h = hear(*s.mixer, 0.5);
    const double plain = height_of(h.left, 1000, 0.1, 0.5);
    CHECK(near(plain, 0.5 * kMiddle, 0.01));
    CHECK(steepest(h.left) < plain * kTurn * 1000 / 48000 * 1.1);       // no click where it goes round
    s.mixer->set_pitch(v, 1.5f);
    h = hear(*s.mixer, 0.5);
    CHECK(height_of(h.left, 1500, 0, 0.5) > plain * 0.95 && height_of(h.left, 1000, 0, 0.5) < 0.005);
    CHECK(near(s.mixer->position_seconds(v), std::fmod(0.5 + 0.75, 0.1), 0.001) || near(s.mixer->position_seconds(v), 0.1, 0.051));
    s.mixer->set_pitch(v, 0);
    hear(*s.mixer, 0.02);
    const double stands = s.mixer->position_seconds(v);
    CHECK(loudest(hear(*s.mixer, 0.05).left) == 0 && s.mixer->position_seconds(v) == stands && s.mixer->is_playing(v));
    s.mixer->stop(v);
    CHECK(!s.mixer->is_playing(v) || (hear(*s.mixer, 0.01), !s.mixer->is_playing(v)));

    const VoiceId last = s.mixer->play(PlayRequest{.sample = {s.bank, 0}});
    hear(*s.mixer, 0.25);
    s.mixer->leave_loop(last);                          // the round it is in is its last
    hear(*s.mixer, 0.04);
    CHECK(s.mixer->is_playing(last));
    hear(*s.mixer, 0.02);
    CHECK(!s.mixer->is_playing(last));

    // the sample's own rate, volume, pan and pitch
    CHECK(s.mixer->set_defaults({s.bank, 0}, 0.5f, 1.0f, 2.0f, 0) && !s.mixer->set_defaults({s.bank, 9}, 1, 0, 1, 0));
    s.mixer->play(PlayRequest{.sample = {s.bank, 0}, .volume = 0.5f});
    h = hear(*s.mixer, 0.2);
    CHECK(near(height_of(h.right, 2000, 0.05, 0.2), 0.5 * 0.25, 0.01) && loudest(h.left, 0.05) < 0.005);
}

void envelopes_and_fades()
{
    world::Sample one = sample("FLAT", flat(24000), 24000, true);
    one.envelope.attack = {0.1f, false};
    one.envelope.decay = {0.1f, false};
    one.envelope.sustain = 0.5f;
    one.envelope.release = {0.1f, false};
    Stand s({one});
    VoiceId v = s.mixer->play(PlayRequest{.sample = {s.bank, 0}});
    Heard h = hear(*s.mixer, 0.4);
    const double full = 0.5 * kMiddle;
    CHECK(near(at(h.left, 0.05), full * 0.5, 0.002) && near(at(h.left, 0.1), full, 0.002) && near(at(h.left, 0.15), full * 0.75, 0.002) &&
          near(at(h.left, 0.3), full * 0.5, 0.002));
    s.mixer->stop(v);
    h = hear(*s.mixer, 0.2);
    CHECK(near(at(h.left, 0.05), full * 0.25, 0.002) && at(h.left, 0.11) == 0 && !s.mixer->is_playing(v));

    const world::Envelope plain;
    v = s.mixer->play(PlayRequest{.sample = {s.bank, 0}, .envelope = plain, .fade_in_seconds = 0.2f});
    h = hear(*s.mixer, 0.3);
    CHECK(near(at(h.left, 0.1), full * 0.5, 0.003) && near(at(h.left, 0.25), full, 0.002));
    s.mixer->set_volume(v, 0.5f, 0.1f);
    h = hear(*s.mixer, 0.2);
    CHECK(near(at(h.left, 0.05), full * 0.75, 0.003) && near(at(h.left, 0.15), full * 0.5, 0.002));
    s.mixer->set_volume(v, 1);                          // turned at once: heard within a hundredth of a second, without a step
    h = hear(*s.mixer, 0.05);
    CHECK(near(at(h.left, 0.02), full, 0.002) && steepest(h.left) < 0.002);

    s.mixer->pause(v);
    h = hear(*s.mixer, 0.05);
    CHECK(at(h.left, 0.02) == 0 && steepest(h.left) < 0.005 && s.mixer->is_paused(v) && s.mixer->is_playing(v));
    s.mixer->resume(v);
    h = hear(*s.mixer, 0.05);
    CHECK(near(at(h.left, 0.02), full, 0.002) && steepest(h.left) < 0.005 && !s.mixer->is_paused(v));
    s.mixer->pause_group(SoundGroup::effects, true);
    CHECK(loudest(hear(*s.mixer, 0.05).left, 0.02) == 0);
    s.mixer->pause_group(SoundGroup::effects, false);
    s.mixer->set_group_volume(SoundGroup::effects, 0.5f);
    s.mixer->set_master_volume(0.5f);
    CHECK(near(at(hear(*s.mixer, 0.05).left, 0.04), full * 0.25, 0.002));

    s.mixer->stop(v, 0);
    CHECK(!s.mixer->is_playing(v));                     // for the game at once, for the ear in a few milliseconds
    h = hear(*s.mixer, 0.05);
    CHECK(h.left[0] != 0 && at(h.left, 0.01) == 0 && steepest(h.left) < 0.005);
    CHECK(s.mixer->state().voices == 0);
    v = s.mixer->play(PlayRequest{.sample = {s.bank, 0}, .paused = true});
    CHECK(loudest(hear(*s.mixer, 0.05).left) == 0 && s.mixer->is_playing(v));
    s.mixer->stop_all();
    CHECK(!s.mixer->is_playing(v) && s.mixer->state().voices == 0);
}

void sides_and_speakers()
{
    world::Sample both = sample("BOTH", flat(24000), 24000, true);
    both.right = flat(24000, -8192);
    Stand s({sample("ONE", flat(24000), 24000, true), both});
    const auto pair = [&](PlayRequest r) {
        const VoiceId v = s.mixer->play(r);
        const Heard h = hear(*s.mixer, 0.05);
        s.mixer->stop(v, 0);
        hear(*s.mixer, 0.02);
        return core::Vec2{static_cast<float>(at(h.left, 0.04) * 2), static_cast<float>(at(h.right, 0.04) * 2)};
    };
    const auto is = [](core::Vec2 v, double l, double r) { return near(v.x, l, 0.002) && near(v.y, r, 0.002); };
    const SampleId one{s.bank, 0}, two{s.bank, 1};
    CHECK(is(pair({.sample = one}), kMiddle, kMiddle));
    CHECK(is(pair({.sample = one, .pan = -1.0f}), 1, 0) && is(pair({.sample = one, .pan = 1.0f}), 0, 1));
    CHECK(is(pair({.sample = one, .direction = core::kPi / 2}), 1, 0));                 // to the left, as headings turn
    CHECK(is(pair({.sample = one, .direction = core::kPi}), kMiddle, kMiddle));
    CHECK(is(pair({.sample = two}), 1, -0.5) && is(pair({.sample = two, .pan = 1.0f}), 0, -0.5));
    s.mixer->set_speakers(SpeakerMode::surround);
    const core::Vec2 behind = pair({.sample = one, .direction = core::kPi}), ahead = pair({.sample = one, .direction = 0.0f});
    CHECK(near(behind.x * behind.y, -kMiddle * kMiddle, 0.003) && is(ahead, kMiddle, kMiddle));
    s.mixer->set_speakers(SpeakerMode::mono);
    CHECK(is(pair({.sample = one, .pan = -1.0f}), kMiddle, kMiddle));

    // all round the listener: nothing jumps
    s.mixer->set_speakers(SpeakerMode::surround);
    const VoiceId v = s.mixer->play({.sample = one});
    hear(*s.mixer, 0.05);
    double jump = 0;
    for (int i = 0; i < 200; ++i) {
        s.mixer->set_direction(v, static_cast<float>(i) * 0.0628f);
        const Heard h = hear(*s.mixer, 1.0 / 60);
        jump = std::max({jump, steepest(h.left), steepest(h.right)});
    }
    CHECK(jump < 0.01);
}

void queues_and_places_taken()
{
    Stand s({sample("PART", flat(2400)), sample("LONG", flat(24000), 24000, true)}, {.voices = 2});
    const SampleId part{s.bank, 0}, whole{s.bank, 1};
    const VoiceId a = s.mixer->play({.sample = part}), b = s.mixer->play({.sample = part, .after = a});
    Heard h = hear(*s.mixer, 0.1);
    CHECK(!s.mixer->is_playing(a) && s.mixer->is_playing(b));
    const Heard more = hear(*s.mixer, 0.11);
    CHECK(near(at(h.left, 0.099), 0.5 * kMiddle, 0.002) && near(more.left[4], 0.5 * kMiddle, 0.002) && near(at(more.left, 0.099), 0.5 * kMiddle, 0.002));
    CHECK(at(more.left, 0.1) == 0 && !s.mixer->is_playing(b));
    const VoiceId late = s.mixer->play({.sample = part, .after = a});                   // it is long over: at once
    CHECK(loudest(hear(*s.mixer, 0.01).left) > 0.3);
    s.mixer->stop(late, 0);

    // a stretch of a sample: from 0.02 s for 0.03 s
    const VoiceId cut = s.mixer->play({.sample = part, .start_seconds = 0.02, .length_seconds = 0.03});
    hear(*s.mixer, 0.01);
    CHECK(near(s.mixer->position_seconds(cut), 0.03, 0.0001));
    hear(*s.mixer, 0.021);
    CHECK(!s.mixer->is_playing(cut));

    const VoiceId quiet = s.mixer->play({.sample = whole, .volume = 0.1f, .importance = 1}), loud = s.mixer->play({.sample = whole, .importance = 1});
    hear(*s.mixer, 0.02);
    CHECK(!s.mixer->play({.sample = part}).valid());                                    // less important than both
    const VoiceId third = s.mixer->play({.sample = whole, .importance = 1});
    CHECK(third.valid() && !s.mixer->is_playing(quiet) && s.mixer->is_playing(loud) && s.mixer->state().voices == 2);

    // many loud ones together stay within what the device can take, and the mixer says how loud they were
    Stand many({sample("LOUD", flat(24000, 32000), 24000, true)});
    for (int i = 0; i < 10; ++i) many.mixer->play({.sample = {many.bank, 0}});
    h = hear(*many.mixer, 0.2);
    CHECK(loudest(h.left) <= 1 && many.mixer->state().peak > 6.5f);
}

} // namespace

void test_voices()
{
    pitch_and_loops();
    envelopes_and_fades();
    sides_and_speakers();
    queues_and_places_taken();
}

} // namespace audio::test
