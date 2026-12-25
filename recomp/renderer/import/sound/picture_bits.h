// The packed numbers of a movie's picture.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace disc {

class PictureBits {
public:
    explicit PictureBits(std::span<const std::byte> from) : from_(from) {}

    unsigned take(unsigned count);                      // 0..16 bits, the highest first; zeros past the end
    void numbers(std::span<std::int16_t> into);         // small ones and runs of zeros take the fewest bits

private:
    std::span<const std::byte> from_;
    std::size_t at_ = 0;
    std::uint32_t held_ = 0;
    unsigned held_bits_ = 0;
};

} // namespace disc
