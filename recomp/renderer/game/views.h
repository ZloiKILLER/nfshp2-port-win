// The game's views as the renderer's: whose picture, where on the window, from where it is seen, through what air.
#pragma once
#include <vector>

#include "app/picture_box.h"
#include "game/scene.h"

namespace game {

app::PictureBox picture_now();          // where on the window this frame's picture is: of the race's shape, or the 4:3 block

void views_begin();                     // the game has worked out its cameras for this frame
// The players' views and the mirror's, those that are drawn; `shown`: what of Frame::instances each of the game's views has.
void views_end(render::Frame &frame, std::vector<render::VisibleInstance> (&shown)[kViewCount]);

struct ViewPlace {                      // a view of the game's in this frame
    bool drawn = false, cut = false;
    world::Camera previous, current;
    render::Rect place;                 // of the window, 0..1
    float aspect = 1;                   // of what is seen: its width over its height
    float stretch = 1;                  // render::View::stretch
    float lines = 0;                    // render::View::lines
};
const ViewPlace &view_place(int id);    // 1, 2: the players'; 3: the mirror's

u32 mirror_texture();                   // the TextureInfo the game shows the mirror's picture with: that of its render target

} // namespace game
