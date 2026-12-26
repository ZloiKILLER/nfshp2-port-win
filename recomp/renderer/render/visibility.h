// Which of a track's scenery a camera sees and at which LOD: the game's rules, for View::scenery. Works on the processor alone.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

#include "render/frame.h"
#include "world/camera.h"
#include "world/track.h"

namespace render {

struct VisibilityRules {
    float aspect = 16.0f / 9.0f;        // of the view
    float lod_scale = 1;                // above 1: the nearer LODs reach farther out and small things stay longer
    core::Flags<world::InstanceFlag> leave_out;         // instances with any of these flags are not drawn
    float farthest = 0;                 // View::farthest
    bool whole_track = false;           // every section, whatever the zones list, but not the things `only_for_zones` names: they are far copies
    std::span<const std::uint8_t> only_for_zones;       // by TrackScene::instances, not 0
    std::span<const std::uint8_t> hidden;               // by TrackScene::instances, not 0: not drawn (a sign that was knocked over and is
                                                        // a moving instance now). Empty: none
};

// The zone the point lies in; null outside all of them.
const world::Zone *zone_at(const world::TrackScene &scene, core::Vec3 position);

// Both cameras of the view count, so nothing pops in between two steps. Instances come by section, near to far within each,
// those at one distance in the order of the scene.
void find_visible_scenery(const world::TrackScene &scene, const world::Camera &previous, const world::Camera &current,
                          const VisibilityRules &rules, std::vector<VisibleInstance> &out);

// The LOD the game's rule gives a model, -1: not drawn.
int choose_lod(const world::Model &model, const world::Camera &camera, core::Vec3 position, float lod_scale = 1);

} // namespace render
