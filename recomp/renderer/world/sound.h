// Recorded sounds as numbers the mixer can play.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace world {

struct EnvelopeStage {
    float seconds = 0;                  // from the stage's beginning to its end; 0: at once. Below 0: it holds, never ending
    bool curved = false;                // the change slows down as it nears the end, as a sound dies away; else even
};

// A voice's loudness over its life: 0 to 1, down to `sustain`, on to 0 for as long as it plays, and from wherever it is to 0 when stopped.
struct Envelope {
    EnvelopeStage attack;
    EnvelopeStage decay;
    float sustain = 1;                  // 0..1
    EnvelopeStage fade{-1, false};
    EnvelopeStage release;
};

struct Sample {
    std::string name;                   // the data's own
    int rate = 0;                       // the rate it plays at with pitch 1, Hz
    std::vector<std::int16_t> left;     // mono: only this
    std::vector<std::int16_t> right;    // stereo: as long as `left`
    bool loops = false;
    std::uint32_t loop_start = 0;       // it goes on from here ...
    std::uint32_t loop_end = 0;         // ... instead of playing this one
    float volume = 1;                   // 0..1, its own, under the volume it is played at
    float pan = 0;                      // -1 left .. 1 right
    float reverb = 0;                   // 0..1: how much of it goes to the reverb
    Envelope envelope;
};

struct SoundBank {
    std::string name;                   // the file's: INGAME, NEWEBMW
    std::vector<Sample> samples;
};

} // namespace world
