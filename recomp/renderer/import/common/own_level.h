// Which level of detail the game shows a picture at. It goes by the distance ahead and by how finely the picture lies on the part, and takes no
// notice of how the surface is turned: a road's lines stay white far off, where a card's own measure would have them grey. What the part's
// record says of it becomes a rule in its vertices (world::LevelRule), and render/shaders/own_level.glsl makes the level of it.
#pragma once
#include <cstdint>

#include "world/mesh.h"

namespace disc {

struct PictureMeasure {                 // of the picture on the disc, whatever is shown in its place
    int width = 0, height = 0;
    int level_words = 0;                // what its record adds: sixteenths of a level
    int steepness = 0;                  // each doubling of the distance is 1 << steepness levels, 0 or 1
};

// density: how many times the picture lies on a square metre of the part. facing_z, facing_angle: of its cone (facing_cone).
world::LevelRule level_rule(float density, std::int16_t facing_z, std::uint16_t facing_angle, const PictureMeasure &picture);

} // namespace disc
