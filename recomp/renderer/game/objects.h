// The models the game draws in a frame: cars, drivers, props, dashboards, the sky, the showroom.
#pragma once
#include <span>
#include <vector>

#include "game/scene.h"
#include "world/instance.h"

namespace game {

struct DrawnCar {                       // what the shadows and the reflections go by
    u32 info = 0;                       // CarRenderInfo
    int slot = 0;                       // app::CarPlaces: a scene of the split screen shows one car at two places
    std::uint8_t views = 0;             // render::only_in: who sees it here
    core::Affine previous, current;
    core::Vec3 low, high;               // its box
    float sunlight = 1;                 // how much of the sun reaches it: 0 in a tunnel
    u32 patch = 0;                      // the picture of the shade under it (TextureInfo), 0: none
    float shade = 0;                    // how dark that is
    std::vector<core::Vec3> corners;    // of that, on the ground, in the world
    std::uint64_t owner = 0;
};

void objects_begin();
// After models_flush: the instances and what each view of the game's shows of them, by view number.
void objects_end(render::Frame &frame, std::vector<render::VisibleInstance> (&views)[kViewCount]);
const std::vector<DrawnCar> &objects_cars();
std::uint32_t light_rig_of(u32 light_context);          // the frame's light_rigs, world::kNone: not set up in this frame
u32 objects_car_now();                                  // the CarRenderInfo being drawn, 0: none
// From where that car is now to where it was a step before. Between two cars, where the game lays a pyramid over the one it has just drawn
// (Be The Cop): that one's.
core::Affine objects_car_way();
void objects_car_patch(u32 info, float strength, std::span<const core::Vec3> corners);  // a piece of the shade under that car
bool objects_player_car_drawn();                        // in the last frame
void objects_shadows(render::Frame &frame);             // of all cars; after pictures_flush

} // namespace game
