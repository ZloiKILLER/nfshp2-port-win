// Which material class a surface of the disc is: one answer for every combination of the disc's words, or an error that names it.
#pragma once
#include <string>

#include "core/result.h"
#include "import/common/texture_file.h"
#include "world/material.h"

namespace disc {

struct SurfaceWords {
    // the picture's
    BlendWord blend = BlendWord::opaque;
    bool see_through = false;
    bool on_surface = false;            // lies on another one: a layer above 0
    // the model part's
    bool lit = false;
    bool road_shine = false;
    bool reflects = false;
    // the model's
    bool sky = false;
};

std::string describe(const SurfaceWords &words);

// - solid stands for solid and cutout: only the picture's pixels tell them apart.
// - A see-through part of the sky is sky too; it is the one that writes no depth.
// - What reflects but is not lit (two trucks standing by the road, some tyres) is paint whose light is in its vertices
//   (world::SurfaceLight::in_vertices): the game adds the reflection to picture x vertex colour.
core::Result<world::MaterialClass> surface_class(const SurfaceWords &words);

// The light of a surface with these words. A light material says how strongly it reflects even for a surface that does not: every car's
// wheel blur, and windows while the game leaves the reflection out. Such a surface gets none: glass shows as much as its light says over
// what is behind it, however clear it is itself (until 2026-12-30 a blur that was hardly there lit the whole rim up).
world::SurfaceLight light_of(world::SurfaceLight material, const SurfaceWords &words);

// The place of a see-through picture among the others, the lowest drawn first (world::Material::order). The game draws what is not sorted
// by distance with the solid things, before all that is: those get -8..-1, the sorted ones 0..7. A place it does not know is the last.
constexpr int draw_order(int picture_order, bool sorted)
{
    return (picture_order < 0 || picture_order > 7 ? 7 : picture_order) - (sorted ? 0 : 8);
}

} // namespace disc
