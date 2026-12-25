#include "import/sound/text.h"

namespace disc {

std::string fixed_text(std::span<const std::byte> field)
{
    std::string text;
    for (const std::byte b : field) {
        const unsigned c = std::to_integer<unsigned>(b);
        if (c == 0) break;
        if (c < 0x80) {
            text.push_back(static_cast<char>(c));
        } else {
            text.push_back(static_cast<char>(0xc0 | c >> 6));
            text.push_back(static_cast<char>(0x80 | (c & 0x3f)));
        }
    }
    return text;
}

} // namespace disc
