// The police cars of a LAN race, the same ones for everybody: a Hot Pursuit's, or those that its host has let into another kind. Each game's own police (tCopManager) goes after its own player only, and what it
// takes off the road's side for that is that game's car until it lets it go: the others show it by that game's messages (lan_police.cpp). Here is what
// goes over the wire, how many cars there are, and whose each is.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "lan_kinds.h"
#include "lan_traffic.h"

const int kPolicePlaces = 8;                    // the game's places for racers and police together
const int kPoliceMost = 6;                      // two players at least
// how many police cars this race has. on: the host's word, where it is the host's to say
inline int police_cars(bool on, uint32_t kind, int players)
{
    const int n = kind == LAN_HOT_PURSUIT || (on && lan_free_police(kind)) ? kPolicePlaces - players : 0;
    return n < 0 ? 0 : n > kPoliceMost ? kPoliceMost : n;
}

// what a police car does. The first two may be broken off for something better, by another game too
enum PoliceDoes : int8_t { POLICE_FREE = -1, POLICE_WAITS, POLICE_PATROLS, POLICE_WRECKED, POLICE_BLOCKS, POLICE_CHASES, POLICE_TICKETS, POLICE_DOES };
inline bool police_busy(int does) { return does >= POLICE_WRECKED; }

// What each game says its police cars do, ours too. Two may have taken the same one at once: it is whose it is busy for, else the lower slot's. Every
// game has the same words, so all come to the same
struct PoliceSays {
    int8_t does[8][kPoliceMost];                // by slot; POLICE_FREE: it is not that one's
    PoliceSays() { memset(does, POLICE_FREE, sizeof does); }
    void gone(int slot) { memset(does[slot], POLICE_FREE, sizeof does[slot]); }
    int owner(int k) const                      // -1: nobody's
    {
        int best = -1;
        for (int s = 0; s < 8; s++)
            if (does[s][k] != POLICE_FREE && (best < 0 || (police_busy(does[s][k]) && !police_busy(does[best][k])))) best = s;
        return best;
    }
};

// A police car goes as a car of the traffic does; its flags: the lights (0 to 2 as the game has them), the siren (0 to 4), what it does
inline uint8_t police_flags(uint32_t lights, uint32_t siren, int does) { return (uint8_t)((lights & 3) | (siren & 7) << 2 | (uint32_t)does << 5); }
inline uint32_t police_lights(uint8_t flags) { return flags & 3u; }
inline uint32_t police_siren(uint8_t flags) { return flags >> 2 & 7u; }
inline int police_does(uint8_t flags) { return flags >> 5; }

const uint8_t MSG_POLICE = 7;
#pragma pack(push, 1)
struct PoliceMessage {
    uint8_t kind = MSG_POLICE, seed = 0;
    float times[2] = {};                        // lan_traffic.h, kTimesEnd
    uint8_t tyres = 0;                          // which of its player's own are burst, a bit each
    uint8_t strip = 0;                          // 1: there is a spike strip at its road block
    float belt[4] = {};                         // from x, y to x, y
    uint8_t count = 0;                          // the cars that are this game's: any other is not (any more)
    TrafficCar28 car[kPoliceMost] = {};
    size_t size() const { return offsetof(PoliceMessage, car) + sizeof *car * count; }
};
#pragma pack(pop)
static_assert(offsetof(PoliceMessage, tyres) == kTimesEnd, "the times are where every message has them");

// as the game may have it: whole, cars there are, each once, somewhere on a track; a strip across a road
inline bool police_sound(const uint8_t *data, size_t n)
{
    PoliceMessage m;
    const size_t head = offsetof(PoliceMessage, car);
    if (n < head || n > sizeof m) return false;
    memcpy(&m, data, n);
    if (m.count > kPoliceMost || n != m.size() || m.tyres > 15 || m.strip > 1) return false;
    float times[2], belt[4];
    memcpy(times, data + offsetof(PoliceMessage, times), sizeof times), memcpy(belt, data + offsetof(PoliceMessage, belt), sizeof belt);
    for (const float t : times) if (!(t >= 0 && t < 4.0e7f)) return false;
    if (m.strip) {
        for (const float v : belt) if (!(std::fabs(v) < 1.0e5f)) return false;
        const float across = std::hypot(belt[2] - belt[0], belt[3] - belt[1]);
        if (!(across > 0.5f && across < 60)) return false;
    }
    uint32_t seen = 0;
    for (int i = 0; i < m.count; i++) {
        const TrafficCar28 c = m.car[i];
        if (c.k >= kPoliceMost || (seen >> c.k & 1) || police_does(c.flags) >= POLICE_DOES || !traffic_car_sound(c)) return false;
        seen |= 1u << c.k;
    }
    return true;
}
