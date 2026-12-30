// The sun of a track: where it is and the pictures laid over its place on the screen.
#pragma once
#include "import/common/library_builder.h"
#include "import/world/chunk_index.h"
#include "world/environment.h"

namespace disc {

// No sun in the file is a sun that is not present. The layers' pictures go into the builder's library.
//   size: 384 of the disc's pixels are the height of the picture, across. Up and down the console showed them 384 / 448 as large.
//   offset: x to the right, y down.
core::Result<world::Sun> read_sun(const ChunkIndex &file, int track, LibraryBuilder &builder);

} // namespace disc
