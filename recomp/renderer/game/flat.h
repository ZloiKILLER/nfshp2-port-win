// Everything the game draws straight onto the screen: menus, gauges, letters, movies, the mirror in its frame, colours over a player's
// view. Each is one square of a picture (ePoly::Render); no list or packet is made of it. Their places on a wide picture are wide.cpp's.
#pragma once
#include "game/scene.h"

namespace game {

void flat_begin();
void flat_end(render::Frame &frame);    // after pictures_flush
void paint_squares_alike();             // the disc's paints have just been read

} // namespace game
