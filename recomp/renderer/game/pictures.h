// The game's pictures on the card: each made once, when something first shows it, and again only when its pixels change (movies). The
// pixels come from today's decoder (recomp/runtime/native_tex.cpp), so data/replace, the sharp letters and gauges, the buttons
// are the same here as there. (The track's own pictures, its water too, come with its library: import/common/library_builder.h.)
#pragma once
#include <vector>

#include "game/engine.h"
#include "game/game.h"
#include "native.h"
#include "world/ids.h"

namespace game {

// How much of a TextureInfo decides what kind of surface shows it.
struct PictureWords {
    unsigned char blend = 0;            // the console's: 0x0a none, 0x44 over by alpha, 0x48 added, 0x42 taken away
    bool gloss_in_alpha = false, sorted = false, see_through = false, writes_depth = true;
    int layer = 0, order = 0;           // order: among what is see-through (disc::draw_order)
};
PictureWords picture_words(u32 info);

struct KeptPicture;

struct Picture {
    const NativeTexture *source = nullptr;
    world::TextureRef ref;              // valid from pictures_flush on
    u32 made = 0, times = 0;            // the frame its pixels last came, how often they did
    bool film = false;                  // a movie by its name
    bool changes = false;               // a movie, or what comes as fast as one: one picture of the card, written over, without smaller levels
    u32 asked = ~0u;                    // the last frame somebody asked for it; the next two are by the first who did in that frame:
    bool sees_through = false;          // shown blended
    bool gloss_in_alpha = false;        // its alpha says how much it shines: all of its colours show
    core::NameHash name;                // the game's, whole
    int width = 0, height = 0;          // of what lies on the card
    int made_width = 0, made_height = 0;                // of `ref`, if it changes
    bool is_grid = false;               // the menus' grid: grid_place()
    int batch = -1;                     // pictures made together leave together
    KeptPicture *kept = nullptr;        // or: the port's larger picture that it shows
};

// The picture a TextureInfo shows now, null: none. The pointer stays good for as long as something shows the picture.
Picture *picture_of(u32 info);
inline world::TextureRef ref_of(const Picture *p) { return p ? p->ref : world::TextureRef{}; }

// The menus' grid of lines goes on past its picture's edges. The picture on the card is not the game's: one whole period of the lines,
// which repeats without a seam. st: a place as the game's own picture has it.
core::Vec2 grid_place(core::Vec2 st);

// The frame's end: what is new goes to the card, what nobody has shown for long leaves it.
void pictures_flush(std::vector<Change> &changes);

// The larger pictures of the race's own (the dials, the mirror, the count, the map of the track) are made while it is loaded and not when it
// first shows them; once a frame. track: 0 in the menus.
void pictures_for_race(bool loading, int track);
// What is on the card and shown by nobody leaves it: there is no memory for something else.
void pictures_spare();

// A library is taken off the card when no frame on its way can show it any more.
void remove_later(world::LibraryId library);
void remove_later(world::TextureRef changing);

} // namespace game
