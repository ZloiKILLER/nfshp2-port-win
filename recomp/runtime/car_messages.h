// The messages of a race between the players' games: [kind][the race seed's low byte][...]. They go through the host's game as they are (lan_wire.h);
// lan_cars.cpp makes and takes them.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "lan_kinds.h"
#include "lan_police.h"
#include "lan_traffic.h"
#include "lan_wire.h"

// 1: the two times (lan_traffic.h, kTimesEnd), floats: the body's place 3, velocity 3, rotation 9, spin 3; 2: u32 the finish (lan_kinds.h) and u32 how
// far its player came, laps by 1/1000; 3: its game stands still for a moment, and its car waits; 4: how many laps (1 to 32), and for each the race's time at its end,
// float, ms; 5: LanCopSays; 6: MSG_CARS; 7: MSG_POLICE; 8: MSG_BOT, a computer racer's 1, 2 or 4 (lan_wire.h, kLanBot)
enum : uint8_t { MSG_STATE = 1, MSG_FINISH = 2, MSG_HOLD = 3, MSG_LAPS = 4, MSG_COP = 5, MSG_BOT = kLanBot };
const size_t kStateBytes = kTimesEnd + 18 * 4 + 4, kFinishBytes = 10, kMostLapsSaid = 32;

// Where a racer's car is, 30 times a second, and what its driver does
#pragma pack(push, 1)
struct StateMessage {
    enum : uint8_t { TYRES = 15, HORN = 16, REVERSE = 32, LIGHTS = 64, ALL = 127 };       // TYRES: the burst ones, a bit each; LIGHTS: flashed
    uint8_t kind = MSG_STATE, seed = 0;
    float times[2] = {-1, -1};                  // lan_traffic.h, kTimesEnd
    float body[18] = {};                        // car::Pose
    int16_t steer = 0;                          // the front wheels, 1/65536 of a turn
    uint8_t brake = 0;                          // 1/255 of all it has
    uint8_t does = 0;                           // the bits above
};
#pragma pack(pop)
static_assert(sizeof(StateMessage) == kStateBytes, "the bytes of a state");

// Be the Cop, from the game of each who is the police: whom it chases, how beaten up each car is by it, who is arrested
#pragma pack(push, 1)
struct LanCopSays {
    uint8_t kind = MSG_COP, seed = 0;
    uint8_t arrested = 0;                       // a bit a slot
    uint8_t lights = 0;                         // 0 to 2 as the game has them (off, slow, fast), and 4: the siren is on, 8: it is arresting somebody
    int8_t chases = -1;                         // a slot, -1 nobody
    uint8_t damage[8] = {};                     // in 1/250 of what stops a car
    float seconds = 0;                          // left to the police
};
#pragma pack(pop)
static_assert(sizeof(LanCopSays) == 17, "seventeen bytes");

// Two cops: the car is beaten up by both together. Each one's game has the whole of it, and says what its own cop has dealt
inline uint8_t damage_byte(float damage) { return (uint8_t)(std::clamp(damage, 0.0f, 1.0f) * 250 + 0.01f); }
const int kBeatenUp = 249;                      // both bytes together: the car stops
struct SharedDamage {
    float theirs = 0;                           // how much of it is the other's
    float own(float all) const { return std::max(all - theirs, 0.0f); }
    float with(float all, uint8_t said)         // the other has dealt so much by now
    {
        const float mine = own(all), both = mine + said / 250.0f;
        all = both > 0.998f ? 1 : both;
        theirs = all - mine;
        return all;
    }
};
// And they have one time together: the game's clock stands still while its cop arrests somebody, and so must the other's
struct CopClock {
    float seconds = 0, at = -1.0e9f;            // left to the other, and when it said so, race time in ms
    bool still = false;
    void said(float left, bool stands_still, float now) { seconds = left, still = stands_still, at = now; }
    float keep(float ours, float now) const     // what ours should have left
    {
        const float theirs = still ? seconds : seconds - (now - at) / 1000;
        return ours > 0 && now - at < 3000 && theirs > ours + (still ? 0 : 1) ? theirs : ours;
    }
};

// Another player's message, as the physics may have it: a kind there is, numbers that are numbers, a car that is somewhere on a track and no faster
// than anything there goes. Whatever is not so is left out; a later state follows.
inline bool car_message_sound(const uint8_t *m, size_t n)
{
    const auto within = [](const float *f, int count, float most) {
        for (int i = 0; i < count; i++) if (!(std::fabs(f[i]) <= most)) return false;           // (NaN is within nothing)
        return true;
    };
    if (n < 2) return false;
    switch (m[0]) {
    case MSG_HOLD: return true;
    case MSG_CARS: return traffic_sound(m, n);
    case MSG_POLICE: return police_sound(m, n);
    case MSG_FINISH: {
        uint32_t ticks = 0;
        if (n >= kFinishBytes) memcpy(&ticks, m + 2, 4);
        return ticks >= kCopIsDone || (ticks > 0 && ticks < 4000u * 3600 * 6);
    }
    case MSG_LAPS: {
        if (n < 3 || !m[2] || m[2] > kMostLapsSaid || n != 3 + 4 * (size_t)m[2]) return false;
        float before = 0;
        for (size_t i = 0; i < m[2]; i++) {
            float t;
            memcpy(&t, m + 3 + 4 * i, 4);
            if (!(t > before && t < 4.0e7f)) return false;
            before = t;
        }
        return true;
    }
    case MSG_COP: {
        LanCopSays s;
        if (n != sizeof s) return false;
        memcpy(&s, m, sizeof s);
        const float seconds = s.seconds;
        return s.chases >= -1 && s.chases < 8 && seconds >= 0 && seconds < 36000;
    }
    case MSG_BOT: {
        if (!lan_of_bot(m, n) || m[2] >= 8) return false;
        const uint8_t *const its = m + kLanBotHead;
        return (its[0] == MSG_STATE || its[0] == MSG_FINISH || its[0] == MSG_LAPS) && car_message_sound(its, n - kLanBotHead);
    }
    case MSG_STATE: {
        if (n != kStateBytes || m[n - 1] > StateMessage::ALL) return false;
        float times[2], f[18];
        memcpy(times, m + 2, 8), memcpy(f, m + kTimesEnd, sizeof f);
        if (!within(times, 2, 4.0e7f) || !within(f, 3, 1.0e5f) || !within(f + 3, 3, 400) || !within(f + 6, 9, 2) || !within(f + 15, 3, 1.0e5f)) return false;
        for (int axis = 6; axis < 15; axis += 3) {
            const float len = f[axis] * f[axis] + f[axis + 1] * f[axis + 1] + f[axis + 2] * f[axis + 2];
            if (!(len > 0.25f && len < 4.0f)) return false;
        }
        return true;
    }
    }
    return false;
}
