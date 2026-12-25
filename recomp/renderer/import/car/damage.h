// How a car's bodies dent.
#pragma once
#include <cstddef>
#include <span>
#include <vector>

#include "core/result.h"
#include "world/car.h"

namespace disc {

// The disc packs a key for several vertices in a row; here each vertex has its own, in the file's order. DamageKey::packed keeps the
// disc's bits: 3..7 the sector, 8..13 how much darker the vertex gets, 14..31 the dent, x, y, z; all but the sector are six bits with a
// sign.
core::Result<std::vector<world::DamageModel>> read_damage(std::span<const std::byte> geometry);

// Of one key, for a sector damaged all it can be; times its damage, 0..1. A mark's vertex (the part `scuffs`) is seen where the damage
// of its sector is above a half.
constexpr int damage_sector(std::uint32_t packed) { return static_cast<int>(packed >> 3 & 31); }
core::Vec3 full_dent(std::uint32_t packed);             // metres, added to the position
float full_shade(std::uint32_t packed);                 // added to the red, green and blue of the colour

} // namespace disc
