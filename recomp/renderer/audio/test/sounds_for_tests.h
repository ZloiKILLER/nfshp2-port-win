// Made-up sounds, and measuring what the mix makes of them.
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include "audio/mixer.h"
#include "core/testing.h"

namespace audio::test {

using core::testing::near;

inline constexpr double kTurn = 2 * std::numbers::pi;

inline std::vector<std::int16_t> tone(double hertz, int rate, std::size_t samples, double level = 0.5)
{
    std::vector<std::int16_t> out(samples);
    for (std::size_t i = 0; i < samples; ++i)
        out[i] = static_cast<std::int16_t>(std::lround(level * 32768 * std::sin(kTurn * hertz * static_cast<double>(i) / rate)));
    return out;
}

inline world::Sample sample(std::string name, std::vector<std::int16_t> left, int rate = 24000, bool loops = false)
{
    world::Sample s;
    s.name = std::move(name);
    s.rate = rate;
    s.loops = loops;
    s.loop_end = loops ? static_cast<std::uint32_t>(left.size()) : 0;
    s.left = std::move(left);
    return s;
}

struct Heard {
    std::vector<float> left, right;
};
inline Heard hear(Mixer &mixer, double seconds, std::size_t at_once = 480)
{
    Heard h;
    std::vector<float> block;
    for (std::size_t left = static_cast<std::size_t>(std::lround(seconds * mixer.rate())); left > 0;) {
        const std::size_t frames = std::min(left, at_once);
        block.assign(frames * 2, 9.0f);
        mixer.render(block);
        for (std::size_t i = 0; i < frames; ++i) h.left.push_back(block[i * 2]), h.right.push_back(block[i * 2 + 1]);
        left -= frames;
    }
    return h;
}

inline double at(const std::vector<float> &v, double seconds, int rate = 48000) { return v[static_cast<std::size_t>(std::lround(seconds * rate))]; }
inline double loudest(const std::vector<float> &v, double from = 0, double till = 1e9, int rate = 48000)
{
    double most = 0;
    for (std::size_t i = static_cast<std::size_t>(from * rate); i < v.size() && static_cast<double>(i) < till * rate; ++i) most = std::max(most, std::abs(static_cast<double>(v[i])));
    return most;
}
inline double steepest(const std::vector<float> &v)     // the biggest step from one sample to the next: a click stands out
{
    double most = 0;
    for (std::size_t i = 1; i < v.size(); ++i) most = std::max(most, std::abs(static_cast<double>(v[i]) - static_cast<double>(v[i - 1])));
    return most;
}
// How much of one frequency there is: the height of that sine.
inline double height_of(const std::vector<float> &v, double hertz, double from, double till, int rate = 48000)
{
    double a = 0, b = 0, n = 0;
    for (std::size_t i = static_cast<std::size_t>(from * rate); i < static_cast<std::size_t>(till * rate) && i < v.size(); ++i, ++n) {
        a += static_cast<double>(v[i]) * std::sin(kTurn * hertz * static_cast<double>(i) / rate);
        b += static_cast<double>(v[i]) * std::cos(kTurn * hertz * static_cast<double>(i) / rate);
    }
    return 2 * std::hypot(a, b) / std::max(n, 1.0);
}

class ToneStream : public world::SoundStream {
public:
    ToneStream(int rate, int channels, std::size_t frames, double level = 0.5, int wait_ms = 0)
        : rate_(rate), channels_(channels), frames_(frames), level_(level), wait_ms_(wait_ms)
    {
    }
    int rate() const override { return rate_; }
    int channels() const override { return channels_; }
    std::size_t read(std::span<std::int16_t> into) override
    {
        if (wait_ms_ > 0) std::this_thread::sleep_for(std::chrono::milliseconds(wait_ms_));
        std::size_t done = 0;
        for (; done + static_cast<std::size_t>(channels_) <= into.size() && at_ < frames_; ++at_)
            for (int c = 0; c < channels_; ++c) into[done++] = static_cast<std::int16_t>(level_ * 32768 * (c ? 0.5 : 1.0));
        return done;
    }
    bool rewind() override
    {
        at_ = 0;
        return true;
    }
    double length_seconds() const override { return static_cast<double>(frames_) / rate_; }

private:
    int rate_, channels_;
    std::size_t frames_, at_ = 0;
    double level_;
    int wait_ms_;
};

void test_voices();
void test_places();
void test_streams();
void test_threads();

} // namespace audio::test
