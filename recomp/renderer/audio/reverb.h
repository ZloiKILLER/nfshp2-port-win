// The room the sounds are in. The formulas that give each kind its sound are the mixer's.
#pragma once
#include <cstdint>

namespace audio {

enum class ReverbKind : std::uint8_t { none, room, studio_small, studio_medium, studio_large, hall, space, echo, delay, pipe };

struct Reverb {
    ReverbKind kind = ReverbKind::none;
    float volume = 0;                   // 0..1, of the room's answer
    float delay_seconds = 0;            // echo and delay only
    float feedback = 0;                 // echo and delay only, 0..1
    friend bool operator==(const Reverb &, const Reverb &) = default;
};

} // namespace audio
