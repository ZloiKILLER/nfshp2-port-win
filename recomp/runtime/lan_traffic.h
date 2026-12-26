// The traffic of a LAN race, the same cars for everybody: each is driven by one player's game, and the others show it by that game's messages
// (lan_cars.cpp). Here is what goes over the wire, and whose car is whose.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

const int kTraffic = 6;                         // the game's own number of them
// A message with places in it begins [kind][the seed's low byte][float: the time of the race the places are of][float: the time it is as this is said],
// both ms, by its sender's clock; -1 before the lights
const size_t kTimesEnd = 2 + 2 * 4;
const uint8_t MSG_CARS = 6;                     // then [how many, 1 to 4] and as many cars
const size_t kTrafficHead = kTimesEnd + 1, kTrafficMost = 4;

#pragma pack(push, 1)
struct TrafficCar28 {
    uint8_t k, flags;                           // which of the six; 1 always, 2 and 4 its lights, 8 it drives against the race
    float pos[3];                               // its centre
    int16_t vel[3], turn[4];                    // by 1/256 m/s; a quaternion x y z w by 1/32767
};
#pragma pack(pop)
static_assert(sizeof(TrafficCar28) == 28, "a car in 28 bytes");

// rot: rows, the car's axes
inline void traffic_pack(TrafficCar28 &c, const float *pos, const float *vel, const float *rot)
{
    const auto s16 = [](float v) { return (int16_t)std::lround(std::clamp(v, -32767.0f, 32767.0f)); };
    float q[4];
    const float trace = rot[0] + rot[4] + rot[8];
    if (trace > 0) {
        const float s = 2 * std::sqrt(trace + 1);
        q[0] = (rot[5] - rot[7]) / s, q[1] = (rot[6] - rot[2]) / s, q[2] = (rot[1] - rot[3]) / s, q[3] = s / 4;
    } else {
        const int i = rot[0] > rot[4] && rot[0] > rot[8] ? 0 : rot[4] > rot[8] ? 1 : 2, j = (i + 1) % 3, k = (i + 2) % 3;
        const float s = 2 * std::sqrt(std::max(1e-9f, 1 + rot[4 * i] - rot[4 * j] - rot[4 * k]));
        q[i] = s / 4, q[j] = (rot[3 * i + j] + rot[3 * j + i]) / s, q[k] = (rot[3 * k + i] + rot[3 * i + k]) / s, q[3] = (rot[3 * j + k] - rot[3 * k + j]) / s;
    }
    const float p[3] = {pos[0], pos[1], pos[2]};
    memcpy(c.pos, p, sizeof p);
    for (int i = 0; i < 3; i++) c.vel[i] = s16(vel[i] * 256);
    for (int i = 0; i < 4; i++) c.turn[i] = s16(q[i] * 32767);
}
inline void traffic_unpack(const TrafficCar28 &c, float *pos, float *vel, float *rot)
{
    memcpy(pos, c.pos, 12);
    for (int i = 0; i < 3; i++) vel[i] = c.vel[i] / 256.0f;
    float q[4], d = 0;
    for (int i = 0; i < 4; i++) q[i] = c.turn[i] / 32767.0f, d += q[i] * q[i];
    d = 1 / std::sqrt(std::max(d, 1e-9f));
    const float X = q[0] * d, Y = q[1] * d, Z = q[2] * d, W = q[3] * d;
    const float r[9] = {1 - 2 * (Y * Y + Z * Z), 2 * (X * Y + Z * W), 2 * (X * Z - Y * W), 2 * (X * Y - Z * W), 1 - 2 * (X * X + Z * Z), 2 * (Y * Z + X * W),
                        2 * (X * Z + Y * W), 2 * (Y * Z - X * W), 1 - 2 * (X * X + Y * Y)};
    memcpy(rot, r, sizeof r);
}

// a car as the physics may have it: somewhere on a track, and turned some way
inline bool traffic_car_sound(const TrafficCar28 &c)
{
    float p[3], d = 0;
    memcpy(p, c.pos, 12);
    for (const float v : p) if (!(std::fabs(v) < 1.0e5f)) return false;
    for (const int16_t v : c.turn) d += (float)v * v / (32767.0f * 32767.0f);
    return d > 0.5f;
}
// a message: whole, a time of the race, cars there are
inline bool traffic_sound(const uint8_t *m, size_t n)
{
    if (n < kTrafficHead + 28) return false;
    const uint8_t count = m[kTimesEnd];
    if (count < 1 || count > kTrafficMost || n != kTrafficHead + 28 * (size_t)count) return false;
    float times[2];
    memcpy(times, m + 2, 8);
    for (const float t : times) if (!(t >= 0 && t < 4.0e7f)) return false;
    for (int i = 0; i < count; i++) {
        TrafficCar28 c;
        memcpy(&c, m + kTrafficHead + 28 * i, 28);
        if (c.k >= kTraffic || !traffic_car_sound(c)) return false;
    }
    return true;
}

// Whose the k-th car is: the race's players (slots, a bit each) by turns, from one the race's seed picks; of a player who is not there now, the
// next one's. Everybody works it out alike. -1: nobody's
inline int traffic_owner(int k, uint32_t seed, uint32_t slots, uint32_t there)
{
    int list[32], n = 0;
    for (int s = 0; s < 32; s++) if (slots >> s & 1) list[n++] = s;
    for (int i = 0; i < n; i++) {
        const int s = list[(seed % (uint32_t)n + (uint32_t)k + (uint32_t)i) % (uint32_t)n];
        if (there >> s & 1) return s;
    }
    return -1;
}
