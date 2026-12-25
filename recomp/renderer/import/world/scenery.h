// Puts the scenery up: models of the sections' kinds, instances of their places, the sky apart.
#pragma once
#include <vector>

#include "core/result.h"
#include "import/common/library_builder.h"
#include "import/world/scenery_file.h"
#include "import/world/track_report.h"
#include "world/track.h"

namespace disc {

// Fills instances, sections, sky and reflection_sky of the scene. `solids` are the track's own and are changed on the way; `shared` are
// those every track may use.
core::Result<bool> place_scenery(LibraryBuilder &builder, std::vector<SceneryFileSection> &sections, std::vector<Solid> &solids, std::vector<Solid> &shared,
                                 world::TrackScene &scene, TrackReport &report);

} // namespace disc
