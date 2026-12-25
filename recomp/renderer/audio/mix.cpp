// The mixing itself: runs on the device's thread, takes no memory and waits for nothing but the lock.
#include <algorithm>
#include <cmath>

#include "audio/mixer_state.h"

namespace audio {
namespace {

constexpr float kPauseSeconds = 0.005f;
constexpr float kLimitBack = 0.2f;                      // seconds the limiter takes to let go

// The most samples a block can need: the fastest play, and the filter's own.
constexpr std::size_t kMostSamples = kBlock * static_cast<std::size_t>(kFastestPlay) + 4;

// How many frames begin before `samples` samples have gone by.
std::size_t frames_until(std::uint64_t samples, std::uint32_t part, SamplePlace step, std::size_t most)
{
    samples = std::min<std::uint64_t>(samples, 1u << 30);
    const SamplePlace end = samples << 32;
    if (part >= end) return 0;
    return step == 0 ? most : static_cast<std::size_t>(std::min<std::uint64_t>((end - part + step - 1) / step, most));
}

// Samples of a voice as they are heard, over its loop and past its end; [0] is the one before the place it is at.
void fetch(const Voice &v, const std::vector<std::int16_t> &from, std::span<float> into)
{
    const auto size = static_cast<std::uint32_t>(from.size());
    const world::Sample &s = *v.sample;
    std::uint32_t at = v.at;
    if (v.round_again && at == s.loop_start) at = s.loop_end;
    into[0] = at > 0 && at <= size ? static_cast<float>(from[at - 1]) * (1.0f / 32768) : 0.0f;
    at = v.at;
    std::size_t done = 1;
    while (done < into.size()) {
        if (v.loops && at >= s.loop_end) at = s.loop_start;
        const std::uint32_t end = v.loops ? s.loop_end : size;
        if (at >= end) break;
        const std::size_t count = std::min<std::size_t>(into.size() - done, end - at);
        for (std::size_t i = 0; i < count; ++i) into[done + i] = static_cast<float>(from[at + i]) * (1.0f / 32768);
        done += count;
        at += static_cast<std::uint32_t>(count);
    }
    std::fill(into.begin() + static_cast<std::ptrdiff_t>(done), into.end(), 0.0f);
}

} // namespace

struct Mixer::State::Block {
    std::size_t frames = 0;
    std::array<std::array<float, kBlock>, 2> dry = {}, wet = {};
    std::array<float, kSoundGroupCount> group_from = {}, group_till = {};
    std::array<std::array<float, kBlock>, 2> line;      // of the one being mixed: its channels at the mix's rate
    std::array<float, kMostSamples> samples;
};

bool Mixer::State::ready_to_sound(Player &p) const
{
    const bool still = p.paused || group_paused[static_cast<std::size_t>(p.group)] || p.step == 0;
    const float gate = still ? 0.0f : 1.0f;
    if (p.faders.gate.target() != gate) p.faders.gate.set(gate, p.begun ? frames(kPauseSeconds) : 0);
    if (p.frozen() && (p.leaving || (p.stopping && p.step == 0))) p.over = true;        // nothing would ever finish it
    return !p.frozen();
}

void Mixer::State::add(Player &p, Block &block, std::size_t count, const float *levels)
{
    const std::size_t rest = block.frames - p.begins, group = static_cast<std::size_t>(p.group);
    const Faders::Gains g = p.faders.advance(static_cast<int>(rest), block.group_from[group], block.group_till[group]);
    const float part = 1 / static_cast<float>(rest), wet_step = (g.wet_till - g.wet_from) * part;
    for (std::size_t c = 0; c < p.channels; ++c)
        for (std::size_t side = 0; side < 2; ++side) {
            const float from = g.from[c][side], step = (g.till[c][side] - from) * part;
            if (from == 0 && step == 0) continue;
            const float *line = block.line[c].data();
            float *dry = block.dry[side].data() + p.begins, *wet = block.wet[side].data() + p.begins;
            for (std::size_t i = 0; i < count; ++i) {
                const float after = static_cast<float>(i + 1);
                const float sound = line[i] * (levels ? levels[i] : 1.0f) * (from + step * after);
                dry[i] += sound;
                wet[i] += sound * (g.wet_from + wet_step * after);
            }
        }
    p.begun = true;
    if (p.stopping && p.faders.fade.now() == 0) p.over = true;
}

std::size_t Mixer::State::mix_one(Voice &v, Block &block)
{
    if (v.aim == Voice::Aim::place) aim_voice(v, v.begun ? frames(kSettleSeconds) : 0);
    if (!ready_to_sound(v)) return 0;
    const std::size_t rest = block.frames - v.begins;
    std::array<float, kBlock> levels;
    v.envelope.fill(std::span(levels).first(rest));

    const world::Sample &s = *v.sample;
    const std::uint64_t to_end = v.loops ? v.samples_left : std::min<std::uint64_t>(v.samples_left, s.left.size() - std::min<std::size_t>(v.at, s.left.size()));
    const std::size_t count = frames_until(to_end, v.part, v.step, rest);
    if (count > 0) {
        const std::size_t needed = static_cast<std::size_t>((v.part + v.step * (count - 1)) >> 32) + 4;
        for (std::size_t c = 0; c < v.channels; ++c) {
            const std::span<float> samples = std::span(block.samples).first(needed);
            fetch(v, c ? s.right : s.left, samples);
            resample(samples, v.part, v.step, std::span(block.line[c]).first(count));
        }
    }
    add(v, block, count, levels.data());

    const SamplePlace gone = v.part + v.step * count;
    const std::uint64_t whole = gone >> 32;
    v.part = static_cast<std::uint32_t>(gone);
    if (v.samples_left != std::numeric_limits<std::uint64_t>::max()) v.samples_left -= std::min(whole, v.samples_left);
    std::uint64_t at = v.at + whole;
    if (v.loops && at >= s.loop_end) {
        at = s.loop_start + (at - s.loop_end) % (s.loop_end - s.loop_start);
        v.round_again = true;
    } else if (whole > 0 && at > s.loop_start) {
        v.round_again = false;
    }
    v.at = static_cast<std::uint32_t>(std::min<std::uint64_t>(at, std::numeric_limits<std::uint32_t>::max()));
    if (count < rest || whole >= to_end) {
        v.over = true;
        return v.begins + count;
    }
    if (v.envelope.over()) v.over = true;
    return block.frames;
}

std::size_t Mixer::State::mix_one(Stream &s, Block &block)
{
    if (!ready_to_sound(s)) return 0;
    if (!s.begun && !s.feed->can_begin()) return 0;
    const std::size_t rest = block.frames - s.begins;
    const bool all = s.feed->all_read();                // asked before how much there is: then that is all there will be
    const std::size_t ready = s.feed->ready();
    const std::size_t count = frames_until(all ? ready : ready - std::min<std::size_t>(ready, 2), s.part, s.step, rest);
    const bool starves = !all && count < rest;
    if (starves && !s.starving) ++starved;
    s.starving = starves;

    const SamplePlace gone = s.part + s.step * count;
    const std::size_t whole = std::min(static_cast<std::size_t>(gone >> 32), ready);
    if (count > 0) {
        const std::size_t needed = static_cast<std::size_t>((s.part + s.step * (count - 1)) >> 32) + 4;
        const std::span<float> samples = std::span(block.samples).first(needed);
        for (std::size_t c = 0; c < s.channels; ++c) {
            const std::size_t there = std::min(needed - 1, ready);
            samples[0] = s.before[c];
            s.feed->look(c, samples.subspan(1, there));
            std::fill(samples.begin() + static_cast<std::ptrdiff_t>(1 + there), samples.end(), 0.0f);
            resample(samples, s.part, s.step, std::span(block.line[c]).first(count));
            if (whole > 0) s.before[c] = whole < needed ? samples[whole] : samples[needed - 1];
        }
        s.feed->take(whole);
    }
    add(s, block, count, nullptr);
    s.part = static_cast<std::uint32_t>(gone);
    s.heard += whole;
    if (all && (count < rest || whole >= ready)) {
        s.over = true;
        return s.begins + count;
    }
    return block.frames;
}

// One after another; whoever waits for one that ends begins at that very frame.
template <class T, class Tag>
void Mixer::State::mix_all(core::SlotMap<T, Tag> &players, Block &block)
{
    players.each([&](core::Key<Tag>, T &p) {
        p.mixed = false;
        p.begins = 0;
        if (!p.waiting) return;
        const T *before = players.find(p.after);
        p.waiting = before && !before->gone();
    });
    for (bool more = true; more;) {
        more = false;
        players.each([&](core::Key<Tag> id, T &p) {
            if (p.mixed || p.waiting || p.over) return;
            p.mixed = true;
            const std::size_t end = mix_one(p, block);
            if (!p.over) return;
            players.each([&](core::Key<Tag>, T &next) {
                if (!next.waiting || next.over || next.after != id) return;
                next.waiting = false;
                next.begins = std::min(end, block.frames);
                next.mixed = next.begins == block.frames;               // from the next block on
                more = true;
            });
        });
    }
}

void Mixer::State::mix(std::span<float> stereo)
{
    Block block;
    block.frames = stereo.size() / 2;
    const int count = static_cast<int>(block.frames);
    for (std::size_t g = 0; g < group_volume.size(); ++g) {
        block.group_from[g] = group_volume[g].now();
        block.group_till[g] = group_volume[g].advance(count);
    }
    mix_all(voices, block);
    mix_all(streams, block);
    room.add(std::span(block.wet[0]).first(block.frames), std::span(block.wet[1]).first(block.frames), std::span(block.dry[0]).first(block.frames),
             std::span(block.dry[1]).first(block.frames));

    const float master_from = master.now(), master_step = (master.advance(count) - master_from) / static_cast<float>(count);
    float loudest = 0;
    for (std::size_t i = 0; i < block.frames; ++i)
        for (std::size_t side = 0; side < 2; ++side) {
            const float v = block.dry[side][i] * (master_from + master_step * static_cast<float>(i + 1));
            stereo[i * 2 + side] = v;
            loudest = std::max(loudest, std::abs(v));
        }
    block_peak = std::max(block_peak, loudest);

    // too loud together: turned down at once, up again slowly
    const float wanted = loudest > 1 ? 1 / loudest : 1.0f, before = limit;
    limit = std::min(wanted, limit + static_cast<float>(count) / (kLimitBack * static_cast<float>(setup.rate)));
    if (before == 1 && limit == 1) return;
    for (std::size_t i = 0; i < block.frames; ++i) {
        const float gain = before + (limit - before) * static_cast<float>(i + 1) / static_cast<float>(count);
        for (std::size_t side = 0; side < 2; ++side) stereo[i * 2 + side] = std::clamp(stereo[i * 2 + side] * gain, -1.0f, 1.0f);
    }
}

void Mixer::State::render(std::span<float> stereo)
{
    if (stereo.size() % 2) {
        stereo.back() = 0;
        stereo = stereo.first(stereo.size() - 1);
    }
    {
        std::lock_guard hold(lock);
        block_peak = 0;
    }
    while (!stereo.empty()) {
        const std::size_t size = std::min(stereo.size(), kBlock * 2);
        std::lock_guard hold(lock);
        mix(stereo.first(size));
        stereo = stereo.subspan(size);
        if (stereo.empty()) peak = block_peak;
    }
}

} // namespace audio
