// The game's models on the card: a solid in the game's memory is unpacked once and kept; after that it is only named. A body that gets
// dented has its vertices sent again.
#pragma once
#include <array>
#include <vector>

#include "game/engine.h"
#include "game/game.h"
#include "game/pictures.h"
#include "world/instance.h"

namespace game {

enum class Showroom : bool { no, yes };                 // the light materials have two sets of numbers: for a race and for the menus' car

struct Shape {
    world::LibraryId library;           // these valid from models_flush on
    world::ModelId model;
    world::MeshId mesh;
    world::DynamicMeshId dynamic;       // its vertices have changed since it was made
    core::Vec3 low, high;               // of its vertices
    bool on_bones = false, sees_through = false;
    u32 bones = 0, seen = 0;            // the frame it was last asked for
    int batch = -1;
    u32 refused = 0;                    // the frame the card had no memory for it; 0: it is there
    u32 unbent = 0;                     // the frame it had none for its vertices as they have changed; 0: they are there
};

// How a solid is asked for: its strips' flags that do not count this time (no light: 0x80, no road shine: 0x40, no reflection: 0x100),
// and which of its strips are wanted.
struct ShapeWish {
    bool sky = false, with_bones = false;
    Showroom showroom = Showroom::no;
    u32 without = 0;
    bool plain = true, see_through = true;
    bool mirrors = false;               // the glass of a car's own mirrors shows the picture of the mirror's view
};
using Shown = std::array<const Picture *, world::kTextureSlotCount>;

// What a solid looks like now, null: nothing to draw. `look` gets the pictures of its texture table.
Shape *shape_of(u32 solid, const ShapeWish &wish, Shown &look);

void models_flush(std::vector<Change> &changes);        // the frame's end, after pictures_flush

} // namespace game
