#include "import/sound/adpcm.h"

#include <algorithm>

namespace disc {
namespace {

struct Predictor {
    int newest, before;                 // 64ths
};
constexpr std::array<Predictor, 5> kPredictors = {{{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}}};

} // namespace

void AdpcmDecoder::decode(std::span<const std::byte, kBlockBytes> block, std::span<std::int16_t, kBlockSamples> samples)
{
    const unsigned head = std::to_integer<unsigned>(block[0]);
    const unsigned shift = (head & 15) > 12 ? 9 : head & 15;
    const Predictor by = kPredictors[std::min<std::size_t>(head >> 4, kPredictors.size() - 1)];
    for (std::size_t i = 0; i < kBlockSamples; ++i) {
        const unsigned both = std::to_integer<unsigned>(block[2 + i / 2]);
        const unsigned step = i % 2 ? both >> 4 : both & 15;
        const int change = static_cast<std::int16_t>(static_cast<std::uint16_t>(step << 12)) >> shift;
        const int sample = std::clamp(change + ((newest_ * by.newest + before_ * by.before + 32) >> 6), -32768, 32767);
        before_ = newest_;
        newest_ = sample;
        samples[i] = static_cast<std::int16_t>(sample);
    }
}

} // namespace disc
