#include "import/sound/picture_bits.h"

namespace disc {

unsigned PictureBits::take(unsigned count)
{
    if (count == 0) return 0;
    while (held_bits_ < count) {
        const auto next = at_ < from_.size() ? std::to_integer<std::uint32_t>(from_[at_]) : 0u;
        ++at_;
        held_ = held_ << 8 | next;
        held_bits_ += 8;
    }
    held_bits_ -= count;
    return (held_ >> held_bits_) & ((1u << count) - 1);
}

void PictureBits::numbers(std::span<std::int16_t> into)
{
    std::size_t done = 0;
    while (done < into.size()) {
        // how many bits the number has: 00 a run of zeros, 01 one bit, 100 101 110 two to four, then a 1 more for each: 1110 11110 ...
        unsigned size;
        if (take(1) == 0) {
            size = take(1);
        } else if (const unsigned two = take(2); two != 3) {
            size = 2 + two;
        } else {
            size = 5;
            while (size < 11 && take(1)) ++size;
        }
        if (size == 0) {
            std::size_t run = take(1) ? take(6) + 9 : take(3) + 1;
            while (run-- > 0 && done < into.size()) into[done++] = 0;
            continue;
        }
        const bool below = take(1);
        const int value = static_cast<int>((1u << (size - 1)) + take(size - 1));
        into[done++] = static_cast<std::int16_t>(below ? -value : value);
    }
}

} // namespace disc
