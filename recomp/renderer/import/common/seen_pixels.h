// The console told how big a thing looks in pixels of its own picture, 512 wide on a 4:3 screen: half the height of such a screen is 192 of
// them. The program tells it as a part of half the picture's height: world::seen_size.
#pragma once

namespace disc {

constexpr float seen_size_of_pixels(float pixels) { return pixels / 192; }

} // namespace disc
