// The sounds of the surroundings and the places that echo.
// OneShotAmbient::side_spread as the game takes the file's angle, which it does not read as a number: 0 is a sound from the middle; pi is
// one from any side by chance, whatever the file's angle; 2 pi (360 degrees in the file) is one from the left and the right at once.
#pragma once
#include "import/world/chunk_index.h"
#include "world/soundscape.h"

namespace disc {

core::Result<world::Soundscape> read_soundscape(const ChunkIndex &file, int track);

} // namespace disc
