// Surfaces of the scenery that lie in one plane, one over the other: the same wall in a near and in a far section, a pavement on the road
// under it, two pieces of one mesh. The game's own depth was in coarse steps, and of two in one step the one drawn later stayed. A fine
// depth tells them apart by its last bits, and both show in patches that change with every move of the camera. So the order is fixed here:
// - on top is what the game draws later: by the place of its picture among the others (Material::order), then by the section, the place in
//   the section's boxes and the part of the mesh;
// - where the game never shows both (one is far and stands in for the other), the near one.
#pragma once
#include "core/jobs.h"
#include "world/track.h"

namespace disc {

struct DoubleSurfaces {                 // what was found
    int raised = 0;                     // submeshes of instances with a rank above 0
    int highest = 0;                    // the highest rank there would be; what is above world::kHighestRank gets that one
    int split = 0;                      // submeshes made of others whose own triangles lay over each other
    double seconds = 0;
};

// Gives the scene its ranks. A submesh that lies over itself is split, but for the pages of flip books. The meshes must still have their vertices, and only_for_zones be known.
DoubleSurfaces order_double_surfaces(world::TrackScene &scene, core::JobPool &jobs);

} // namespace disc
