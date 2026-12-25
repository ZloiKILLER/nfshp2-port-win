// What the player's hands mean here: keys, mouse and gamepad turned into wishes. The list on the screen (F1) is made of the same table.
#pragma once
#include <string>
#include <vector>

#include "platform/input.h"

namespace app {

struct Wishes {                                         // since the last look
    // Held, for as long as they are held.
    float ahead = 0, right = 0, up = 0;                 // -1..1
    float turn_rate_left = 0, turn_rate_up = 0;         // -1..1, a stick held over
    bool fast = false, slow = false;
    // By how much, all told since the last look.
    float turn_left = 0, turn_up = 0;                   // radians, from the mouse
    float speed_notches = 0;
    // Once a press.
    int track = 0;                                      // -1 the one before, 1 the next
    int car = 0;                                        // the same
    bool other_direction = false;
    bool next_paint = false;
    bool next_weather = false;
    bool drive_first = false, drive_second = false;
    bool ride_along = false;
    bool next_music = false, no_music = false;
    bool help = false;
    bool keep_picture = false;
    bool window_mode = false;
    bool escape = false;
    bool click = false;                                 // in the window

    // Adds what came later: several pictures may pass between two world steps, or several steps between two pictures.
    void add(const Wishes &later);
    // The share of step i when `steps` world steps take these wishes: what was turned is spread evenly, a press counts in the first.
    Wishes part(int i, int steps) const;
};

// `mouse_looks`: the mouse is held and turns the camera.
Wishes read_wishes(const platform::InputState &input, bool mouse_looks, float mouse_sensitivity);

struct KeyLine {
    std::string keys, meaning;
};
const std::vector<KeyLine> &key_list();

} // namespace app
