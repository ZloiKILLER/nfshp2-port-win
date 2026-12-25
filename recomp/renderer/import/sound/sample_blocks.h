// One recorded sound of a bank, decoded whole.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace disc {

struct DecodedSample {
    std::vector<std::int16_t> samples;
    bool loops = false;
    std::uint32_t loop_start = 0, loop_end = 0;
    bool ended = false;                 // false: the data stops before the sound says it is over
};

// The blocks say themselves where the sound ends and where its loop begins.
DecodedSample decode_sample(std::span<const std::byte> body, std::size_t at);

} // namespace disc
