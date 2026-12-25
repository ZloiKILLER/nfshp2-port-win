// Names in the disc's sound files.
#pragma once
#include <cstddef>
#include <span>
#include <string>

namespace disc {

// The text of a field of fixed size, to its first zero, as UTF-8 (the disc writes Latin-1).
std::string fixed_text(std::span<const std::byte> field);

} // namespace disc
