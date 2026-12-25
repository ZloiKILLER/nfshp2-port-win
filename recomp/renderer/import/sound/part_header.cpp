#include "import/sound/part_header.h"

#include <array>
#include <cstdint>
#include <cstring>

namespace disc {
namespace {

std::uint32_t big_endian(std::span<const std::byte> b, std::size_t at)
{
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v = v << 8 | std::to_integer<std::uint32_t>(b[at + i]);
    return v;
}

} // namespace

std::optional<PartHeader> read_part_header(core::FileReader &file, std::size_t at)
{
    std::array<std::byte, kPartHeaderBytes> b;
    if (file.read(at, b) != b.size() || std::memcmp(b.data(), "VAGp", 4) != 0) return std::nullopt;
    const PartHeader header{big_endian(b, 12), static_cast<int>(big_endian(b, 16) & 0xffffff)};
    if (header.rate < 1000 || header.rate > 192000) return std::nullopt;
    return header;
}

} // namespace disc
