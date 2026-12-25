// What the screen under the game's window can show: whether Windows has it in HDR, its peak and the white of other windows.
#pragma once

namespace game {

struct ScreenLight {
    bool hdr = false;
    float white = 203;                  // nits; BT.2408's where Windows does not say
    float peak = 1000;
};

ScreenLight screen_light();             // looked at once a second at most; one thread asks
bool screen_in_hdr();                   // as of the last look, for any thread

} // namespace game
