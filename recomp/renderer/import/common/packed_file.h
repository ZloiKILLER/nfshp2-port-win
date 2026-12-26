// The disc's packed files (.LZC): the tracks, the common models, the menus. An install writes them unpacked since version 0.13; one of 0.12
// or before has them as the disc does.
#pragma once
#include <cstddef>
#include <span>

#include "core/files.h"
#include "core/result.h"

namespace disc {

bool is_packed(std::span<const std::byte> file);                        // by the mark at its start, as the game tells
core::Result<core::Bytes> unpack_file(std::span<const std::byte> file); // one that is_packed

} // namespace disc
