// Where on the window the game's picture lies.
#pragma once

namespace app {

struct PictureBox {                     // pixels
    int left = 0, top = 0, width = 0, height = 0;
    friend bool operator==(const PictureBox &, const PictureBox &) = default;
};
// The largest one of that shape (its width over its height), in the window's middle. The whole window if it is that shape but for two pixels.
PictureBox picture_box(int window_width, int window_height, float shape);

} // namespace app
