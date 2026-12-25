#include "import/sound/sample_blocks.h"

#include "import/sound/adpcm.h"

namespace disc {
namespace {

void add_block(AdpcmDecoder &decoder, std::span<const std::byte> body, std::size_t at, std::vector<std::int16_t> &to)
{
    std::int16_t samples[kBlockSamples];
    decoder.decode(body.subspan(at).first<kBlockBytes>(), samples);
    to.insert(to.end(), samples, samples + kBlockSamples);
}

} // namespace

DecodedSample decode_sample(std::span<const std::byte> body, std::size_t at)
{
    DecodedSample sound;
    AdpcmDecoder decoder;
    std::size_t loop_from = at, block = at;
    for (; block + kBlockBytes <= body.size() && !sound.ended; block += kBlockBytes) {
        const unsigned flags = std::to_integer<unsigned>(body[block + 1]);
        if (flags & kLoopStart) loop_from = block;
        add_block(decoder, body, block, sound.samples);
        sound.ended = flags & kLastBlock;
        sound.loops = sound.ended && (flags & kGoesOn);
    }
    if (!sound.loops) return sound;

    // The decoder goes on over the loop with what it remembers of the end, so the beginning of the second round differs a little from
    // the first, and that is what makes it join without a click. The differing stretch is added and the loop moved behind it.
    const std::size_t loop_first = (loop_from - at) / kBlockBytes * kBlockSamples;
    const std::size_t first_round = sound.samples.size();
    std::vector<std::int16_t> second;
    for (std::size_t b = loop_from; b < block; b += kBlockBytes) add_block(decoder, body, b, second);
    std::size_t differs = second.size();
    while (differs > 0 && second[differs - 1] == sound.samples[loop_first + differs - 1]) --differs;
    sound.samples.insert(sound.samples.end(), second.begin(), second.begin() + static_cast<std::ptrdiff_t>(differs));
    sound.loop_start = static_cast<std::uint32_t>(loop_first + differs);
    sound.loop_end = static_cast<std::uint32_t>(first_round + differs);
    if (sound.loop_start == sound.loop_end) sound.loop_start = static_cast<std::uint32_t>(first_round);     // the whole round differs
    return sound;
}

} // namespace disc
