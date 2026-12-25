// The game's named light materials.
#pragma once
#include <span>
#include <string>
#include <vector>

#include "core/name.h"
#include "core/result.h"
#include "world/material.h"

namespace disc {

inline constexpr core::NameHash kDefaultLightMaterial{0x2c420d64};

struct LightMaterial {
    std::string name;
    core::NameHash hash;
    world::SurfaceLight race;
    world::SurfaceLight menu;           // for the car in the menus' showroom
};

core::Result<std::vector<LightMaterial>> read_light_materials(std::span<const std::byte> file);

} // namespace disc
