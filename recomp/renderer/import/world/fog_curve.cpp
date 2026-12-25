#include "import/world/fog_curve.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace disc {
namespace {

// The game's camera: its depth is offset + scale / distance, 23 bits, and a step of the fog's table is 4096 of them. What is nearer than
// the 256 steps reach, 4 metres, has the first step's fog (world::kFogFromHere).
constexpr double kNear = 0.5, kFar = 10000, kDepthNear = 0x800000, kDepthFar = 16;
constexpr double kScale = kFar * kNear * (kDepthNear - kDepthFar) / (kFar - kNear);
constexpr double kOffset = (kDepthFar * kFar - kDepthNear * kNear) / (kFar - kNear);
constexpr int kSteps = 256, kDepthsInStep = 4096;
constexpr float kPower = 4;
constexpr float kFirstOfAll = -1700;                    // half a metre ahead: nobody begins it nearer
constexpr int kPowers = 150;                            // tried above the game's, a hundredth apart

// The game's quick power: the number's bits taken as its logarithm. Up to a fifth below the true one.
float quick_power(float x, float power)
{
    constexpr float kOneBits = 1065353216.0f;
    const float bits = static_cast<float>(std::bit_cast<std::int32_t>(std::max(x, 0.01f)));
    return std::bit_cast<float>(static_cast<std::int32_t>(bits * power + (1 - power) * kOneBits));
}

double distance_at(double step) { return kScale / ((kSteps - 0.5 - step) * kDepthsInStep - kOffset); }

struct Step {
    float log = 0, cover = 0;                           // of the part of the way it is at; the game's own
};

float error_with(std::span<const Step> steps, float power)
{
    float error = 0;
    for (const Step &s : steps) error = std::max(error, std::abs(std::exp(s.log * power) - s.cover));
    return error;
}

} // namespace

float fog_of_step(float first, int step)
{
    const float at = static_cast<float>(step);
    return at < first ? 0 : quick_power((at - first) / (kSteps - 1 - first), kPower);
}

float distance_of_step(int step) { return static_cast<float>(distance_at(step)); }

FogCurve fog_curve(float first)
{
    first = std::clamp(first, kFirstOfAll, static_cast<float>(kSteps - 2));
    std::array<Step, kSteps> table;
    std::size_t count = 0;
    for (int step = std::max(0, static_cast<int>(std::floor(first)) + 1); step < kSteps; ++step)
        table[count++] = {std::log((static_cast<float>(step) - first) / (kSteps - 1 - first)), fog_of_step(first, step)};
    const std::span<const Step> steps(table.data(), count);
    // The quick power lies under the true one: a somewhat higher power fits it best. The error falls up to that one and rises after it.
    const auto power_of = [](int i) { return kPower + static_cast<float>(i) * 0.01f; };
    int low = 0, high = kPowers;
    while (low < high) {
        const int middle = (low + high) / 2;
        if (error_with(steps, power_of(middle)) <= error_with(steps, power_of(middle + 1))) high = middle;
        else low = middle + 1;
    }
    return {static_cast<float>(distance_at(first)), static_cast<float>(distance_at(kSteps - 1)), power_of(low), error_with(steps, power_of(low))};
}

} // namespace disc
