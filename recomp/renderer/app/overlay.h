// The few lines the viewer writes over its picture.
#pragma once
#include <string>
#include <vector>

#include "app/screen_text.h"
#include "render/frame.h"

namespace app {

struct OverlayText {
    std::string card;                                   // and pictures a second, GPU ms
    std::string track;                                  // which, and its weather
    std::string news;                                   // what is being loaded or what went wrong; empty: nothing
    bool help = false;
};
void write_overlay(std::vector<render::Quad> &quads, const ScreenText &letters, int width, int height, const OverlayText &text);

} // namespace app
