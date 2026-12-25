// A small town made by sums: every kind of surface and every kind of thing a frame can hold, without any of the game's data.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "render/renderer.h"

namespace generated {

struct Town {
    world::AssetLibrary scenery_assets, car_assets;
    std::vector<world::Instance> scenery;               // never moves
    std::vector<std::uint32_t> lods;                    // nothing chooses by size here: always 0
};
Town make_town();

struct Loaded {                         // on a renderer
    world::LibraryId scenery_library, car_library;
    render::SceneryId scenery;
    world::DynamicMeshId dent;
    world::TextureRef movie;
};
bool load(render::Renderer &renderer, const Town &town, Loaded &out);

struct Choice {                         // what a frame has
    bool cars = true;
    bool mirror = true;
    bool surroundings = true;
    bool effects = true;                // particles, triangles, sun
    bool hud = true;
    bool fog = true;
    bool person = true;                 // skinned
    bool lamps = false;                 // the cars' shadows are of three lamps over each, as in a tunnel, not of the sun
    int players = 1;
};
// The step at `seconds` of a drive down the street; the one before it was 1/60 s earlier.
render::Frame frame_at(const Loaded &loaded, const Town &town, double seconds, int width, int height, const Choice &choice = {});

world::Camera camera_at(double seconds);

} // namespace generated
