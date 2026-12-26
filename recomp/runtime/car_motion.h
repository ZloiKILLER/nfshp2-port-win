// How a car moves between the words its own game says of it, 30 a second (lan_cars.cpp): where it is at any time of the race, by the last few of them.
// Numbers only: no game, no network.
#pragma once
#include <algorithm>
#include <cmath>

namespace car {

struct Vec3 { float x = 0, y = 0, z = 0; };
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float by) { return {a.x * by, a.y * by, a.z * by}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 unit(Vec3 a) { const float l = length(a); return l > 1e-6f ? a * (1 / l) : a; }
inline Vec3 between(Vec3 a, Vec3 b, float share) { return a + (b - a) * share; }

// The car's own directions in the world: the rows of the game's matrix
struct Axes {
    Vec3 ahead{1, 0, 0}, side{0, 1, 0}, up{0, 0, 1};
    // true directions again, square to one another, after they were mixed: `ahead` stays, `side` gives way, `up` follows and keeps to its own side
    void straighten()
    {
        ahead = unit(ahead);
        side = unit(side - ahead * dot(ahead, side));
        const Vec3 square = cross(ahead, side);
        up = dot(square, up) < 0 ? square * -1 : square;
    }
};
inline Axes between(const Axes &a, const Axes &b, float share)
{
    Axes mixed = {between(a.ahead, b.ahead, share), between(a.side, b.side, share), between(a.up, b.up, share)};
    mixed.straighten();
    return mixed;
}

// A rigid body as the game has it: its centre, its speed (m/s), its directions, its angular momentum. Eighteen floats, in this order on the wire too
struct Pose {
    Vec3 place, speed;
    Axes axes;
    Vec3 spin;
    void stop() { speed = spin = {}; }
};
static_assert(sizeof(Pose) == 18 * sizeof(float), "eighteen floats and nothing else");
struct Word : Pose {
    double at = -1;                             // the race's time, ms, by the clock of who says it; below 0: before the lights
};

// A turning about an axis of length 1 (or none: 0), so many radians a second
struct Turning {
    Vec3 axis;
    float rate = 0;
    Vec3 turn(Vec3 v, float seconds) const
    {
        const float angle = rate * seconds;
        const Vec3 aside = cross(axis, v);
        return v + aside * std::sin(angle) + cross(axis, aside) * (1 - std::cos(angle));
    }
};
// The bend a car is in, by how its speed's direction changed from one word to a later one. None: it stands, goes straight, or the two are too far apart to tell.
// Nothing on wheels turns faster than 2 rad/s at speed: more than that is a crash
inline Turning bend(const Word &from, const Word &to)
{
    const float seconds = (float)(to.at - from.at) / 1000, slower = std::min(length(from.speed), length(to.speed));
    const Vec3 round = cross(from.speed, to.speed);
    const float sine = length(round);
    if (seconds < 0.005f || seconds > 0.5f || slower < 5 || sine < 0.001f * slower * slower) return {};
    return {round * (1 / sine), std::min(std::atan2(sine, dot(from.speed, to.speed)) / seconds, 2.0f)};
}

// The last words of one car
class Track {
public:
    enum How : char { BETWEEN = 'i', BEYOND = 'e', EARLIER = 'h' };

    // false: it came late, a newer one is here. Before the lights every word is of the same time: heard, and the car stands where the first had it
    bool hear(const Word &w)
    {
        const bool newer = empty() || w.at > last().at;
        if (newer) kept_[heard_++ % kKept] = w;
        return newer || w.at < 0;
    }
    void forget() { heard_ = 0; }
    bool empty() const { return !heard_; }
    int size() const { return (int)std::min(heard_, kKept); }
    const Word &last() const { return before(0); }

    // Where it is at that time; there must be a word
    How at(double time, Word &w) const
    {
        w = last();
        if (time >= w.at) { drive_on(w, (float)(time - w.at) / 1000); return BEYOND; }
        for (int i = 1; i < size(); i++) {
            const Word &a = before(i), &b = before(i - 1);
            if (a.at > time) continue;
            const float share = (float)((time - a.at) / (b.at - a.at));     // straight from one to the other: they are 33 ms apart
            w.place = between(a.place, b.place, share), w.speed = between(a.speed, b.speed, share), w.spin = between(a.spin, b.spin, share);
            w.axes = between(a.axes, b.axes, share);
            return BETWEEN;
        }
        w = before(size() - 1);
        return EARLIER;
    }

private:
    static constexpr unsigned kKept = 12;
    Word kept_[kKept];
    unsigned heard_ = 0;
    const Word &before(int i) const { return kept_[(heard_ - 1 - (unsigned)i) % kKept]; }          // the i-th from the newest

    // Past the newest word, as it mostly is, for that one is a step old: on round the bend it is in. After a quarter of a second without any nobody knows
    // where it is, and it rolls to a stop within as much again
    void drive_on(Word &w, float seconds) const
    {
        const float kSure = 0.25f;
        const float keeps = seconds > kSure ? std::exp(1 - seconds / kSure) : 1;
        if (seconds > kSure) seconds = kSure * (2 - keeps);
        const Turning round = bend(before(std::min(3, size() - 1)), w);
        const Vec3 half_way = round.turn(w.speed, seconds / 2);             // a steady bend: from end to end it went the way it has in the middle
        w.place = w.place + half_way * seconds;
        w.speed = round.turn(half_way, seconds / 2) * keeps, w.spin = w.spin * keeps;
        for (Vec3 *axis : {&w.axes.ahead, &w.axes.side, &w.axes.up}) *axis = round.turn(*axis, seconds);
    }
};

}   // namespace car
