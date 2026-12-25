// Squares given in pixels of the window: menus, gauges, letters, movies.
#pragma once

#include <vector>

#include "render/player_view.h"

namespace render {

// Inside a pass over a picture of size `to` that shows `place` of the window (pixels). Pipe::quad: over the window itself;
// Pipe::quad_behind: into a view's world, where nothing stands before the far distance; Pipe::quad_round: where no car is seen.
void draw_quads(const PictureContext &c, const PlannedQuads &planned, Pipe pipe, const Rect &place, Extent to);

} // namespace render
