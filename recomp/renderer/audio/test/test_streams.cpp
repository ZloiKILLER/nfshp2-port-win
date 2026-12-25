#include <array>
#include <atomic>
#include <cstdlib>
#include <new>

#include "audio/test/sounds_for_tests.h"

namespace {
thread_local bool g_mixing = false;                     // memory taken now is counted
std::atomic<int> g_taken = 0;
} // namespace

void *operator new(std::size_t size)
{
    if (g_mixing) ++g_taken;
    if (void *p = std::malloc(size ? size : 1)) return p;
    std::abort();
}
void operator delete(void *p) noexcept
{
    if (g_mixing && p) ++g_taken;
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept { operator delete(p); }

namespace audio::test {
namespace {

constexpr double kMiddle = 0.7071;
void let_it_read() { std::this_thread::sleep_for(std::chrono::milliseconds(40)); }

} // namespace

void test_streams()
{
    auto mixer = std::move(*Mixer::create({}));
    // 0.3 s of stereo at 32000 Hz
    const StreamId a = mixer->play(StreamRequest{.source = std::make_unique<ToneStream>(32000, 2, 9600)});
    const StreamId b = mixer->queue_after(a, std::make_unique<ToneStream>(24000, 1, 2400));
    CHECK(!mixer->play(StreamRequest{}).valid());
    let_it_read();
    Heard h = hear(*mixer, 0.2);
    CHECK(near(at(h.left, 0.1), 0.5, 0.001) && near(at(h.right, 0.1), 0.25, 0.001) && near(mixer->position_seconds(a), 0.2, 0.0005));
    CHECK(mixer->is_playing(b) && mixer->position_seconds(b) == 0 && mixer->state().streams == 2);
    h = hear(*mixer, 0.21);
    CHECK(near(at(h.left, 0.099), 0.5, 0.001) && near(at(h.left, 0.101), 0.5 * kMiddle, 0.002) && near(at(h.right, 0.199), 0.5 * kMiddle, 0.002));
    CHECK(!mixer->is_playing(a) && !mixer->is_playing(b) && at(h.left, 0.201) == 0 && mixer->state().streams == 0);

    // round and round, over the end of its ring too
    const StreamId loop = mixer->play(StreamRequest{.source = std::make_unique<ToneStream>(48000, 1, 1000), .volume = 0.5f, .loops = true, .fade_in_seconds = 0.1f});
    let_it_read();
    std::vector<float> all;
    for (int i = 0; i < 60; ++i) {
        const Heard part = hear(*mixer, 0.05);
        all.insert(all.end(), part.left.begin(), part.left.end());
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
    double least = 1;
    for (std::size_t i = 9600; i < all.size(); ++i) least = std::min(least, static_cast<double>(all[i]));
    CHECK(least > 0.24 * kMiddle && steepest(all) < 0.002 && near(mixer->position_seconds(loop), 3, 0.001) && mixer->state().streams_starved == 0);
    mixer->pause(loop);
    CHECK(loudest(hear(*mixer, 0.05).left, 0.01) == 0 && mixer->is_playing(loop));
    mixer->resume(loop);
    mixer->set_volume(loop, 1);
    mixer->set_pan(loop, 1);
    h = hear(*mixer, 0.05);
    CHECK(near(at(h.right, 0.04), 0.5, 0.002) && at(h.left, 0.04) < 0.001);
    const StreamId next = mixer->queue_after(loop, std::make_unique<ToneStream>(48000, 1, 48000));
    let_it_read();
    mixer->stop(loop, 0.02f);
    h = hear(*mixer, 0.05);
    CHECK(!mixer->is_playing(loop) && mixer->is_playing(next) && near(at(h.right, 0.04), 0.5, 0.002));        // its volume and pan were taken over
    mixer->stop_all();
    CHECK(!mixer->is_playing(next));

    // a source that cannot keep up: silence and a note of it, no waiting
    const StreamId slow = mixer->play(StreamRequest{.source = std::make_unique<ToneStream>(48000, 1, 48000, 0.5, 60)});
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const auto begun = std::chrono::steady_clock::now();
    hear(*mixer, 0.5);
    CHECK(std::chrono::steady_clock::now() - begun < std::chrono::milliseconds(50));
    CHECK(mixer->state().streams_starved == 1 && mixer->is_playing(slow));
}

// The game's calls and the device's at the same time; the mix itself takes no memory and gives none back.
void test_threads()
{
    auto mixer = std::move(*Mixer::create({.voices = 64}));
    const BankId bank = mixer->add_bank({"TEST", {sample("TONE", tone(500, 22050, 2205), 22050, true), sample("SHORT", tone(900, 16000, 700), 16000)}});
    mixer->set_reverb({ReverbKind::space, 0.85f});
    std::atomic<bool> stop = false;
    std::atomic<int> blocks = 0;
    std::atomic<bool> sane = true;
    std::thread device([&] {
        std::array<float, 960> block;
        g_mixing = true;
        while (!stop) {
            mixer->render(block);
            for (const float v : block) sane = sane && std::abs(v) <= 1;
            ++blocks;
        }
        g_mixing = false;
    });
    std::vector<VoiceId> voices;
    std::uint32_t dice = 1;
    const auto roll = [&](std::uint32_t sides) { return (dice = dice * 1664525 + 1013904223) >> 8 & 0xffffff ? (dice >> 8) % sides : 0u; };
    for (int i = 0; i < 6000; ++i) {
        PlayRequest r{.sample = {bank, roll(2)}, .volume = 0.1f, .reverb = 0.5f};
        r.importance = static_cast<int>(roll(3));
        if (roll(2)) r.place = SoundPlace{.position = {static_cast<float>(roll(200)), 0, 0}, .doppler = 1};
        if (!voices.empty() && roll(4) == 0) r.after = voices[roll(static_cast<std::uint32_t>(voices.size()))];
        voices.push_back(mixer->play(r));
        const VoiceId v = voices[roll(static_cast<std::uint32_t>(voices.size()))];
        mixer->set_pitch(v, 0.5f + static_cast<float>(roll(100)) * 0.02f);
        mixer->set_volume(v, 0.05f);
        if (roll(3) == 0) mixer->stop(v, roll(2) ? 0.0f : -1.0f);
        if (i % 500 == 250) {
            StreamRequest s;
            s.source = std::make_unique<ToneStream>(24000, 2, 24000, 0.1);
            mixer->play(std::move(s));
        }
        if (i % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(mixer->state().voices <= 64);
    mixer->stop_all();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    stop = true;
    device.join();
    CHECK(blocks > 50 && sane && g_taken == 0);
    CHECK(mixer->state().voices == 0 && mixer->state().streams == 0);

    // what it costs: 32 looping voices in the room for ten seconds
    for (int i = 0; i < 32; ++i) mixer->play({.sample = {bank, 0}, .volume = 0.02f, .pitch = 0.7f + 0.05f * static_cast<float>(i), .reverb = 0.5f});
    std::vector<float> block(960);
    const auto begun = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) mixer->render(block);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count();
    std::printf("32 voices and a room: %.2f%% of one core\n", seconds * 10);
    CHECK(seconds < 2);
}

} // namespace audio::test
