#include "app/picture_box.h"

#include <cmath>

namespace app {

PictureBox picture_box(int window_width, int window_height, float shape)
{
    if (window_width <= 0 || window_height <= 0 || shape <= 0) return {};
    const float w = static_cast<float>(window_width), h = static_cast<float>(window_height);
    int width = window_width, height = window_height;
    if (w > h * shape) width = static_cast<int>(std::lround(h * shape));
    else height = static_cast<int>(std::lround(w / shape));
    if (window_width - width <= 2) width = window_width;
    if (window_height - height <= 2) height = window_height;
    return {(window_width - width) / 2, (window_height - height) / 2, width, height};
}

} // namespace app
