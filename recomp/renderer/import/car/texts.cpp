#include "import/car/texts.h"

#include "import/common/chunks.h"

namespace disc {
namespace {

constexpr std::uint32_t kTexts = 0x39000;

} // namespace

std::string find_text(std::span<const std::byte> file, int number)
{
    std::string found;
    each_chunk(file, [&](const Chunk &chunk) {
        if (chunk.id != kTexts) return;
        Record r(chunk.body);
        const std::size_t by_hash = r.u32(76), by_number = r.u32(80), numbers = 100 + by_hash * 8, letters = numbers + by_number * 8;
        for (std::size_t i = 0; i < by_number && r.good(); ++i) {
            if (r.s32(numbers + i * 8) != number) continue;
            // the disc's letters are Latin-1
            for (std::size_t at = letters + r.u32(numbers + i * 8 + 4); at < r.size() && r.u8(at) != 0; ++at) {
                const unsigned c = r.u8(at);
                if (c < 0x80) found += static_cast<char>(c);
                else found += {static_cast<char>(0xc0 | c >> 6), static_cast<char>(0x80 | (c & 0x3f))};
            }
            return;
        }
    });
    return found;
}

} // namespace disc
