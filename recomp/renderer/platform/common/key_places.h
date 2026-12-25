// Which key stands at a place of the keyboard: PC scan codes to platform::Key.
#pragma once
#include <cstdint>

#include "platform/input.h"

namespace platform {

// `code`: without its release bit; `extended`: it came after E0. Key::none for one we have no name for.
Key key_at(std::uint16_t code, bool extended);

} // namespace platform
