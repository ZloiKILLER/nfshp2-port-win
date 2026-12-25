// The cameras of the replay that stand by the road: good looks at the track.
#pragma once
#include <vector>

#include "import/world/chunk_index.h"
#include "import/world/ground.h"
#include "world/track.h"

namespace disc {

core::Result<std::vector<world::CameraHint>> read_cameras(const ChunkIndex &file, const GroundHeight &ground);

} // namespace disc
