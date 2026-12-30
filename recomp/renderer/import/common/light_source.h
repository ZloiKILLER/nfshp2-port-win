// Which pictures shine by themselves, by the disc's names for them.
#pragma once
#include <string_view>

#include "core/name.h"
#include "world/texture.h"

namespace disc {

// hash: of the whole name, of which the disc writes out no more than 23 letters.
world::LightSource light_source_of(std::string_view name, core::NameHash hash);

} // namespace disc
