#include "import/common/chunks.h"

namespace disc {

bool each_chunk(std::span<const std::byte> bytes, std::size_t place, const std::function<void(const Chunk &)> &f)
{
    std::size_t at = 0;
    while (bytes.size() - at >= 8) {
        const std::uint32_t id = *core::read_at<std::uint32_t>(bytes, at), size = *core::read_at<std::uint32_t>(bytes, at + 4);
        if (size > bytes.size() - at - 8) return false;
        f({id, bytes.subspan(at + 8, size), place + at + 8});
        at += 8 + size;
    }
    return true;
}

std::string Record::text(std::size_t o, std::size_t most)
{
    std::string s;
    for (std::size_t i = 0; i < most; ++i) {
        const char c = at<char>(o + i);
        if (c == '\0') break;
        s.push_back(c);
    }
    return s;
}

} // namespace disc
