// What the disc's list of tracks says of one.
#pragma once
#include "import/common/chunks.h"
#include "import/tracks.h"

namespace disc {

inline constexpr std::size_t kTrackRecordBytes = 164;

TrackInfo read_track_record(Record &record, std::size_t at);

} // namespace disc
