// The numbers of the slots a car's materials use beyond those named in world/material.h.
#pragma once
#include "world/material.h"

namespace disc {

inline constexpr int kWindows = 6;      // front, rear, left front, left rear, right front, right rear: as Breakable has them
constexpr world::TextureSlot window_slot(int window)
{
    return static_cast<world::TextureSlot>(static_cast<int>(world::TextureSlot::first_free) + window);
}

// The skin's picture on surfaces that are not painted: the seats, the grille, the mirror's glass. They show the skin's picture as the
// painted ones do, but keep a light of their own, and InstanceLook gives its paint to all surfaces in a skin's slot: so theirs is another.
inline constexpr world::TextureSlot kUnpaintedSkin = static_cast<world::TextureSlot>(static_cast<int>(world::TextureSlot::first_free) + kWindows);
inline constexpr world::TextureSlot kUnpaintedSkinSecond = world::TextureSlot::headlight_glass;            // no car has glass there

static_assert(static_cast<int>(kUnpaintedSkin) < world::kTextureSlotCount);

} // namespace disc
