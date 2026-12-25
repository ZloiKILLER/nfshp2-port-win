// How loud a sound is on the left and on the right.
#pragma once
#include <span>

#include "audio/mixer.h"

namespace audio {

struct Sides {
    float left = 1, right = 1;
};
Sides sides_for_pan(float pan);                         // -1 all left .. 1 all right; both 0.71 in the middle

struct Bearing {
    float pan = 0;
    bool behind = false;
};
Bearing bearing_for_angle(float angle);                 // 0 ahead, growing to the left

// A place in the world as the nearest listener hears it.
struct Placed {
    float volume = 0;
    float angle = 0;
    float pitch = 1;
};
Placed hear_place(const SoundPlace &place, std::span<const Listener> listeners);

} // namespace audio
