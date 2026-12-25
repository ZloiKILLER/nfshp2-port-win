#include "audio/test/sounds_for_tests.h"

using namespace audio::test;

namespace {

void test_banks()
{
    auto made = audio::Mixer::create({});
    if (!CHECK(made.ok())) return;
    audio::Mixer &mixer = **made;
    CHECK(!audio::Mixer::create({.rate = 100}).ok() && !audio::Mixer::create({.voices = 0}).ok());
    world::Sample beep;
    beep.name = "BEEP";
    beep.rate = 24000;
    beep.left.resize(2400);                             // a tenth of a second
    const audio::BankId bank = mixer.add_bank({"INGAME", {beep}});
    const audio::SampleId sample = mixer.find_sample("InGame", "beep");
    CHECK(sample.valid() && sample.bank == bank && !mixer.find_sample("INGAME", "other").valid());
    const audio::VoiceId voice = mixer.play(audio::PlayRequest{.sample = sample});
    CHECK(voice.valid() && mixer.is_playing(voice));
    std::vector<float> block(static_cast<std::size_t>(mixer.rate() / 20) * 2);
    mixer.render(block);
    CHECK(mixer.is_playing(voice) && audio::test::loudest(block) == 0);
    mixer.render(block);
    mixer.render(block);
    CHECK(!mixer.is_playing(voice));

    // a bank of the same name takes its place; what plays goes on
    const audio::VoiceId old = mixer.play(audio::PlayRequest{.sample = sample});
    world::Sample broken = audio::test::sample("BROKEN", std::vector<std::int16_t>(100), 24000, true);
    broken.loop_end = 500;
    broken.right.resize(7);
    const audio::BankId next = mixer.add_bank({"ingame", {beep, broken}});
    CHECK(next.valid() && !(next == bank) && mixer.find_bank("INGAME") == next && !mixer.bank(bank));
    CHECK(mixer.is_playing(old) && !mixer.play(audio::PlayRequest{.sample = sample}).valid());
    CHECK(mixer.bank(next)->samples.size() == 2 && !mixer.bank(next)->samples[1].loops && mixer.bank(next)->samples[1].right.empty());
    const audio::VoiceId voice2 = mixer.play(audio::PlayRequest{.sample = {next, 0}});
    mixer.remove_bank(next);
    CHECK(!mixer.is_playing(voice2) && mixer.is_playing(old));
    CHECK(!mixer.play(audio::PlayRequest{.sample = {next, 0}}).valid() && !mixer.play(audio::PlayRequest{}).valid());
}

} // namespace

int main()
{
    test_banks();
    test_voices();
    test_places();
    test_streams();
    test_threads();
    return core::testing::failures("audio");
}
