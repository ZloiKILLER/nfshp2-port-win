// The loudness of one sound on its way into the mix. Every knob moves over a few milliseconds at least, so that nothing clicks.
#pragma once
#include <array>
#include <cstddef>

#include "audio/glide.h"

namespace audio {

inline constexpr std::size_t kBlock = 64;               // frames mixed at a time
inline constexpr float kSettleSeconds = 0.012f;         // a knob turned at once takes this long

struct Faders {
    // to[c][s]: how much of the source's channel c goes to side s
    using Matrix = std::array<std::array<float, 2>, 2>;

    Glide volume{1}, distance{1}, wet{0}, fade{1}, gate{1};             // gate: 0 while paused
    std::array<std::array<Glide, 2>, 2> to;

    struct Gains {
        Matrix from = {}, till = {};                    // at the block's beginning and end
        float wet_from = 0, wet_till = 0;
    };
    Gains advance(int frames, float group_from, float group_till)
    {
        Gains g;
        const float from = volume.now() * distance.now() * fade.now() * gate.now() * group_from;
        const float till = volume.advance(frames) * distance.advance(frames) * fade.advance(frames) * gate.advance(frames) * group_till;
        g.wet_from = wet.now();
        g.wet_till = wet.advance(frames);
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t s = 0; s < 2; ++s) {
                g.from[c][s] = to[c][s].now() * from;
                g.till[c][s] = to[c][s].advance(frames) * till;
            }
        return g;
    }
    void send(const Matrix &m, int frames)
    {
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t s = 0; s < 2; ++s) to[c][s].set(m[c][s], frames);
    }
    float loudness() const { return volume.now() * distance.now() * fade.now(); }
};

} // namespace audio
