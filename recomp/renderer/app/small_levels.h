// The smaller levels of a picture the program itself makes.
#pragma once
#include "world/texture.h"

namespace app {

// `t` has its largest level only; each further one is the mean of four pixels, down to one pixel. Colours of clear pixels do not count.
void add_small_levels(world::Texture &t);

} // namespace app
