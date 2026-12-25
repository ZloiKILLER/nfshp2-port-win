// What the game makes itself in the world: smoke, sparks, rain, the glow of lamps, splashes, lightning, the patch under a car.
#pragma once
#include <span>

#include "game/scene.h"

namespace game {

void effects_begin();
void effects_end(render::Frame &frame);                 // after pictures_flush

struct Corner {
    core::Vec3 at;
    u32 colour;                                         // the PS2's: 0x80 is one
    core::Vec2 uv;
};
// Pieces of four corners each (a strip: the third and the fourth are opposite the first and the second) that stand still in the world, with
// the picture of a TextureInfo, into the view that is drawn now.
void effects_pieces(u32 picture_info, std::span<const Corner> corners);

} // namespace game
