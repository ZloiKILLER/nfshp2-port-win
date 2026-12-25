// The lights stored with a track: what lights cars as they pass, and the glows at the tunnels' lamps.
#pragma once
#include <vector>

#include "import/world/chunk_index.h"
#include "import/world/track_report.h"
#include "world/environment.h"

namespace disc {

core::Result<std::vector<world::TrackLight>> read_lights(const ChunkIndex &file, TrackReport &report);
core::Result<std::vector<world::LightFlare>> read_flares(const ChunkIndex &file);

} // namespace disc
