#include "import/sound/envelope_word.h"

#include <algorithm>

namespace disc {
namespace {

constexpr std::uint32_t kUsual = 0x1a00000a;
constexpr double kClock = 48000;                        // steps a second
constexpr double kTop = 32767;

// A rate is a step size and how many clock ticks lie between two steps, both powers of two apart in groups of four.
double seconds_for(unsigned rate, bool up)
{
    const int shift = static_cast<int>(rate >> 2), fine = static_cast<int>(rate & 3);
    const double step = static_cast<double>((up ? 7 - fine : 8 - fine) << std::max(0, 11 - shift));
    const double ticks = static_cast<double>(std::uint64_t{1} << std::max(0, shift - 11));
    return kTop / step * ticks / kClock;
}

} // namespace

world::Envelope envelope_from_word(std::uint32_t word)
{
    if (word == 0) word = kUsual;
    world::Envelope e;
    e.attack.seconds = static_cast<float>(seconds_for((word >> 24) & 0x7f, true));
    e.release.seconds = static_cast<float>(seconds_for((word & 31) * 4, false));
    return e;
}

} // namespace disc
