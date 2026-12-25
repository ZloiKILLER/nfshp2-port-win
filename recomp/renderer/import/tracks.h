// Tracks of the disc.
#pragma once
#include <string>
#include <vector>

#include "core/result.h"
#include "import/loading.h"
#include "world/track.h"

namespace disc {

struct TrackInfo {
    int number = 0;                                     // 11 .. 66
    std::string name;
};
std::vector<TrackInfo> list_tracks(const core::FileTree &data);

core::Result<world::TrackScene> load_track(Loading &loading, int number, world::Direction direction);

} // namespace disc
