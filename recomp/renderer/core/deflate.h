// The packing inside PNG and zip files (RFC 1950, 1951), and the CRC-32 they share.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/files.h"
#include "core/result.h"

namespace core {

std::uint32_t crc32(std::span<const std::byte> bytes, std::uint32_t before = 0);        // before: the CRC of what came earlier

Result<Bytes> zlib_unpack(std::span<const std::byte> packed, std::size_t expected_size);
Bytes zlib_pack(std::span<const std::byte> plain);

} // namespace core
