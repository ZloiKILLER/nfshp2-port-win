// The disc's sound blocks: 16 bytes that hold 28 samples of one channel.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace disc {

inline constexpr std::size_t kBlockBytes = 16;
inline constexpr std::size_t kBlockSamples = 28;

// What the second byte of a block says to who plays it. Streams leave it 0.
enum BlockFlag : std::uint8_t { kLastBlock = 1, kGoesOn = 2, kLoopStart = 4 };

class AdpcmDecoder {
public:
    void decode(std::span<const std::byte, kBlockBytes> block, std::span<std::int16_t, kBlockSamples> samples);

private:
    int newest_ = 0, before_ = 0;       // the two samples before the block
};

} // namespace disc
