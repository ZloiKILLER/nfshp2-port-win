// Plays samples at another speed: a soft filter over four of them, the game's own softness.
#pragma once
#include <cstdint>
#include <span>

namespace audio {

// Where between two samples: 32 bits of whole samples, 32 bits of the way to the next.
using SamplePlace = std::uint64_t;
inline constexpr SamplePlace kOneSample = SamplePlace{1} << 32;
inline constexpr double kFastestPlay = 4;               // samples a mixed sample

SamplePlace place_step(double samples_a_frame);         // held to 0 .. kFastestPlay

// `source[1]` is the sample at place 0, `source[0]` the one before it. `source` reaches two samples past the last place.
void resample(std::span<const float> source, SamplePlace place, SamplePlace step, std::span<float> into);

} // namespace audio
