// The track: read from the game's files once a load, on a thread of its own, and put on the card as it is. The game's own drawing of
// scenery is not used; the game only says what is hidden: a sign that was knocked over and lies on the road as a thing of its own.
#pragma once
#include <cstdint>
#include <vector>

#include "app/orbit_guard.h"
#include "game/scene.h"
#include "world/track.h"

namespace game {

struct Track {
    world::TrackScene scene;            // without its pixels and vertices
    world::LibraryId library;
    render::SceneryId scenery;
    std::vector<std::uint8_t> hidden;   // by TrackScene::instances
    std::vector<std::uint8_t> only_for_zones;           // by them too: what a view of the whole track leaves out
    app::SeenGround ground;             // what of it is road and slope: Photo Mode's camera keeps out of it (orbit_guard.cpp)
};

void track_begin();                     // starts reading, takes what has been read; waits for it once a race is on the screen
const Track *track_now();               // null: none is shown
// What of the scenery a view shows. lod_scale: times the player's Draw Distance.
void track_seen(const Track &track, render::View &view, float aspect, float lod_scale);
// The six faces round the car that the first player's camera follows: all paint and glass reflect them. After views_begin and the frame's drawing.
void track_faces(render::Frame &frame);

} // namespace game
