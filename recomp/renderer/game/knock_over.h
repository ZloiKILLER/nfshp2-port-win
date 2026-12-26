// A replay's snapshots since the program's start: the longest one, the room they have, how many had none and were dropped.
#pragma once
#include "ps2.h"

namespace game {

struct SnapshotUse {
    u32 longest = 0, room = 0, dropped = 0;
};
SnapshotUse snapshot_use();

} // namespace game
