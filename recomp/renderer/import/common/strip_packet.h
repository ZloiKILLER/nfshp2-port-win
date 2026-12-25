// One part as the disc has it: orders for the console's vertex processor with the vertices between them, and the words beside them. For
// solid_file.cpp and for the game's own copies of the same parts.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

#include "import/common/solid_file.h"

namespace disc {

// Fills vertices and triangles. False: the packet makes no sense.
bool unpack_strip(std::span<const std::byte> packet, Part &part);

// The part's words for the way it faces. The data's axis points to the side the part cannot be seen from: the game leaves the part out
// when the axis comes towards the camera. angle: 65536 a full turn.
world::FacingCone facing_cone(std::int16_t x, std::int16_t y, std::int16_t z, std::uint16_t angle);

} // namespace disc
