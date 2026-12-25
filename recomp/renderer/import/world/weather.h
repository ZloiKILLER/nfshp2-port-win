// The balls of weather lying about a track.
// How the game mixes the fog at a place (the program's work, not the import's):
//   - a region counts within its radius r. One whose falloff_start f equals its radius is a ground tone, every track has one: the nearest
//     of them counts, with a weight of 1 less the weights of the others, not below 0.
//   - of the others the first three in the list's order count, each with a weight of 1 - (d^2 - f^2) / (r^2 - f^2), at most 1, d being
//     the distance; if these come to more than 1, each is divided by their sum.
//   - intensity, colour and 1 / start are the sums over the regions by their weights.
#pragma once
#include <vector>

#include "import/world/chunk_index.h"
#include "import/world/track_report.h"
#include "world/environment.h"

namespace disc {

core::Result<std::vector<world::WeatherRegion>> read_weather(const ChunkIndex &file, TrackReport &report);

} // namespace disc
