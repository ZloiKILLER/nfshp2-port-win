// One text of a language file, by its number.
#pragma once
#include <cstddef>
#include <span>
#include <string>

namespace disc {

std::string find_text(std::span<const std::byte> file, int number);     // in UTF-8; empty if there is none

} // namespace disc
