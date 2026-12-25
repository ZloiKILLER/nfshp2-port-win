#include "audio/resampler.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace audio {
namespace {

constexpr std::size_t kSteps = 1024;                    // between two samples
constexpr double kPi = std::numbers::pi;

using Weights = std::array<float, 4>;

// A sinc of about half the sound's band under a Blackman window four samples wide: it takes the edge off the high notes, as the game
// has always sounded. Each set of weights adds up to 1.
std::array<Weights, kSteps> make_weights()
{
    const auto weight = [](double distance) {
        const double x = std::abs(distance);
        if (x >= 2) return 0.0;
        const double wave = x < 1e-9 ? 0.512 * kPi : std::sin(0.512 * kPi * x) / x;
        return wave * (0.42 + 0.5 * std::cos(kPi * x / 2) + 0.08 * std::cos(kPi * x));
    };
    std::array<Weights, kSteps> table;
    for (std::size_t i = 0; i < kSteps; ++i) {
        const double part = (static_cast<double>(i) + 0.5) / kSteps;
        double w[4], sum = 0;
        for (int k = 0; k < 4; ++k) sum += w[k] = weight(part - (k - 1));
        for (std::size_t k = 0; k < 4; ++k) table[i][k] = static_cast<float>(w[k] / sum);
    }
    return table;
}

const std::array<Weights, kSteps> kWeights = make_weights();

} // namespace

SamplePlace place_step(double samples_a_frame)
{
    if (!(samples_a_frame > 0)) return 0;
    return static_cast<SamplePlace>(std::min(samples_a_frame, kFastestPlay) * static_cast<double>(kOneSample));
}

void resample(std::span<const float> source, SamplePlace place, SamplePlace step, std::span<float> into)
{
    for (float &out : into) {
        const float *s = source.data() + (place >> 32);
        const Weights &w = kWeights[(place & (kOneSample - 1)) >> 22];
        out = s[0] * w[0] + s[1] * w[1] + s[2] * w[2] + s[3] * w[3];
        place += step;
    }
}

} // namespace audio
