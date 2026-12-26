#include "import/common/packed_file.h"

#include <cstdint>

#include "import/common/chunks.h"

namespace disc {
namespace {

constexpr std::uint32_t kMark = 0x504d4f43;             // "COMP"
constexpr std::size_t kHeadBytes = 16;
constexpr std::uint16_t kStored = 1;                    // only put into the container
constexpr std::size_t kMostOutOfAByte = 9;              // two bytes stand for 18 at most

} // namespace

bool is_packed(std::span<const std::byte> file) { return core::read_at<std::uint32_t>(file, 0) == kMark; }

core::Result<core::Bytes> unpack_file(std::span<const std::byte> file)
{
    Record head(file);
    const std::uint16_t how = head.u16(6);
    const std::size_t size = head.u32(8), whole = head.u32(12);
    if (!head.good() || whole < kHeadBytes || whole > file.size()) return core::Error{"a packed file that is cut off"};
    std::span<const std::byte> from = file.subspan(kHeadBytes, whole - kHeadBytes);
    if (how == kStored) return core::Bytes(from.begin(), from.end());
    if (size > from.size() * kMostOutOfAByte) return core::Error{"a packed file of an impossible size"};

    core::Bytes plain(size);
    std::size_t done = 0;
    while (!from.empty()) {
        // two bytes of marks, the lowest first, for sixteen things: a byte as it is, or a piece of what is unpacked already
        if (from.size() < 2) return core::Error{"a packed file that ends early"};
        unsigned marks = std::to_integer<unsigned>(from[0]) | std::to_integer<unsigned>(from[1]) << 8;
        from = from.subspan(2);
        for (int i = 0; i < 16 && !from.empty(); ++i, marks >>= 1) {
            if (!(marks & 1)) {
                if (done == size) return core::Error{"a packed file that holds more than it says"};
                plain[done++] = from[0];
                from = from.subspan(1);
                continue;
            }
            if (from.size() < 2) return core::Error{"a packed file that ends early"};
            const unsigned a = std::to_integer<unsigned>(from[0]), b = std::to_integer<unsigned>(from[1]);
            from = from.subspan(2);
            const std::size_t back = (a & 0xf0) << 4 | b, count = 3 + (a & 0x0f);
            if (back == 0 || back > done) return core::Error{"a packed file that repeats what it has not said"};
            if (count > size - done) return core::Error{"a packed file that holds more than it says"};
            for (std::size_t n = 0; n < count; ++n, ++done) plain[done] = plain[done - back];       // may run into itself: a pattern again and again
        }
    }
    if (done != size) return core::Error{"a packed file that holds less than it says"};
    return plain;
}

} // namespace disc
