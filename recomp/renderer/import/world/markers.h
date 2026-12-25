// The named points of a track, and the start grid made of them.
#pragma once
#include <vector>

#include "import/world/chunk_index.h"
#include "import/world/ground.h"
#include "import/world/track_path.h"
#include "import/world/track_report.h"
#include "world/track.h"

namespace disc {

std::vector<world::Marker> read_markers(const ChunkIndex &file, const GroundHeight &ground, TrackReport &report);

core::Result<std::vector<world::StartPlace>> start_grid(const std::vector<world::Marker> &markers, world::Direction direction, const TrackPath &path, const GroundHeight &ground,
                                                        TrackReport &report);

} // namespace disc
