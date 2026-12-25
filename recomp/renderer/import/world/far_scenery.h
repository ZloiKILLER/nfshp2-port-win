// The far sections of a track (100 and up) stand in for the near ones where the console's draw distance ended. A view that takes the
// whole track, not only what its zone lists, would show many things twice: the same thing in a near and a far section, or the coarse
// mountain in the fine one.
#pragma once
#include <cstdint>
#include <vector>

#include "world/track.h"

namespace disc {

// Why a thing of a far section is not for a view of the whole track.
enum class FarThing : std::uint8_t {
    shown,                              // it is: nothing else shows it
    not_listed,                         // no zone lists its section: another course's
    twin,                               // a near section or an earlier far one has the same model with the same flags within 1 m across and 15 m up or down
    same_points,                        // each of its vertices is one of the near things' (2 cm), under another model's name: the same, or a mountain of fewer triangles
    coarse,                             // a coarse copy of the near ground: from above 40 % of it or more within 2 m of the near things and 20 % or more under them
};

// By TrackScene::instances. The scene's meshes must still have their vertices.
std::vector<FarThing> far_things(const world::TrackScene &scene);

} // namespace disc
