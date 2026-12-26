// The echo off walls: what stands by the road throws the car's sound back. In every race of one player (the user, 2026-12-25; it was a row
// of Extras for a day), not in the disc's demos.
//
// The game has two such sounds, both whole and neither called. One is the engine heard for a moment from the left or the right as a post, a
// tree or the end of a wall goes by (UpdateTopologyReflections); what does work of it on the disc is the same sound off a car of the traffic
// passed closely. The other is the echo of the tunnels, turned up as a wall comes near and heard from the wall's side
// (UpdateReflectionReverb). The recordings, the distances, the loudness, how fast the echo comes and goes are the game's (the user's word; 1.2 of
// the loudness was tried for an evening).
//
// Where the walls are is worked out here, for the left and the right apart (the user, 2026-12-25: hardly anything on the left, the right all the
// time). The game's own sums know one side at a time: whatever stands nearer takes both sounds, and the echo's fading goes to the middle.
// They also go by the ends of a wall's pieces, 8 m each as a rule, so that a fence said "a post" at every piece, several times a second, and the
// echo wandered from ear to ear along it. How loud a wall is still goes by its pieces' ends: the louder ear has what the game would play.
#include "game/race_rules.h"

#include <algorithm>
#include <cmath>

namespace game {
namespace {

constexpr u32 kSoundsCar = 32, kWalls = 80, kFlags = 84;            // BasePlayerCarSound: pCar, ReverbTopologyCoordinate, EngineReflectionLeft, ...Right
constexpr u32 kCarState = 64, kCarPlace = 96;                       // Car::State, its Position
constexpr u32 kTable = 32, kFlat = 676, kUpright = 680;             // TopologyCoordinate: the polygons near, how many of the ground, how many walls
constexpr u32 kCorners = 48;                                        // TrackPolygon::Vertices, four of 16 bytes
constexpr u32 kViewsCamera = 56, kCameraDirection = 80;
constexpr float kFar = 7;                                           // metres: no echo from there on (ReflectionReverbVolumeDist)
constexpr float kClose = 5;                                         // a post is heard from nearer than this
constexpr float kSlowest = 50 / 3.6f;                               // and not below this speed
constexpr float kRise = 0.333f, kFall = 0.05f;                      // of the way to the echo's loudness, a step
constexpr float kFull = 16383;                                      // the chip's volume at 1

struct Side {
    bool wall = false;                                              // something goes by: the next post is one after a gap
    float target = 0, echo = 0;                                     // 0 to 1
    int posts = 0;                                                  // for the log
    double sum = 0;
};
Side g_side[2];                                                     // left, right
int g_steps = 0;
int g_sent[2] = {};                                                 // the chip's volumes of the echo as they were set last
float g_games_own = 0;                                              // and the game's own echo then

bool wanted() { return in_race() && !in_demo() && LW(var::TheRaceParameters + kRacePlayers) == 1; }

struct Flat {
    float x, y;
};
Flat operator-(Flat a, Flat b) { return {a.x - b.x, a.y - b.y}; }
float dot(Flat a, Flat b) { return a.x * b.x + a.y * b.y; }
Flat read_flat(u32 address) { return {read_float(address), read_float(address + 4)}; }
Flat unit(Flat a)
{
    const float length = std::sqrt(dot(a, a));
    return length > 0 ? Flat{a.x / length, a.y / length} : a;
}

// the walls within 7 m of the car, by the game's own list of them
void gather(Ctx &c, u32 walls, u32 place)
{
    const Ctx saved = c;
    c.r[4].d[0] = walls, c.r[5].d[0] = place, c.r[6].d[0] = 0;
    c.f[12].f = kFar;
    c.r[29].d[0] -= 0x200;
    ps2_call(c, fn::SetInterestBBox);
    c = saved;
}

// What stands on each side of the car: how loud its echo is, and which sides have a post just come up (bit 0 left, bit 1 right).
u32 look(u32 car, u32 walls)
{
    const u32 matrix = call(fn::GetTransformMatrix, {car + kCarState});
    const Flat place = read_flat(car + kCarPlace), right = unit(read_flat(matrix)), ahead = unit(read_flat(matrix + 16));
    const Flat sight = unit(read_flat(LW(call(fn::eGetView, {1}) + kViewsCamera) + kCameraDirection)), ear{sight.y, -sight.x};     // to the right of the picture
    float echo[2] = {};
    bool close[2] = {}, near[2] = {};
    const u32 count = LW(walls + kUpright), first = walls + kTable + LW(walls + kFlat) * 4;
    for (u32 n = 0; n < count; n++) {
        const u32 corners = LW(first + n * 4) + kCorners;
        Flat nearest{};
        float distance = 1e9f;
        for (u32 k = 0; k < 2; k++) {                               // an upright piece seen from above: from its first corner to the third
            const Flat a = read_flat(corners + k * 16) - place, along = read_flat(corners + k * 16 + 16) - place - a;
            const float length = dot(along, along);
            const auto at = [&](float t) { return Flat{a.x + along.x * t, a.y + along.y * t}; };
            const Flat point = at(length > 0 ? std::clamp(-dot(a, along) / length, 0.0f, 1.0f) : 0);
            if (const float d = std::sqrt(dot(point, point)); d < distance) distance = d, nearest = point;
            // a post: what of it lies from beside the car to 7 m ahead, all of that on one side
            const float from = dot(a, ahead), by = dot(along, ahead);
            float t0 = 0, t1 = 1;
            if (by != 0) {
                const float u = -from / by, v = (kFar - from) / by;
                t0 = std::max(t0, std::min(u, v)), t1 = std::min(t1, std::max(u, v));
            } else if (from < 0 || from > kFar) {
                continue;
            }
            if (t0 > t1) continue;
            const float x0 = dot(at(t0), right), x1 = dot(at(t1), right);
            if ((x0 < 0) != (x1 < 0)) continue;
            const float off = std::min(std::abs(x0), std::abs(x1));
            near[x0 >= 0] |= off < kFar, close[x0 >= 0] |= off < kClose;
        }
        // the echo: as loud as the nearer of the piece's two ends is near, in the ear on the side of its nearest point; from straight ahead or
        // behind, in both
        const Flat end0 = read_flat(corners) - place, end1 = read_flat(corners + 32) - place;
        const float loud = 1 - std::sqrt(std::min(dot(end0, end0), dot(end1, end1))) / kFar;
        if (loud > 0) {
            const float side = distance > 0 ? dot(nearest, ear) / distance : 0;
            echo[0] = std::max(echo[0], loud * std::min(1.0f, 1 - side));
            echo[1] = std::max(echo[1], loud * std::min(1.0f, 1 + side));
        }
    }
    u32 posts = 0;
    for (u32 s = 0; s < 2; s++) {
        Side &side = g_side[s];
        side.target = echo[s];
        const bool wall = side.wall ? near[s] : close[s];
        if (wall && !side.wall) posts |= 1u << (dot(sight, ahead) < 0 ? 1 - s : s);         // looking back: the other ear
        side.wall = wall;
    }
    return posts;
}

void log_minute()
{
    if (++g_steps < 3600) return;
    if (g_hle_log)
        fprintf(g_hle_log, "echo: a minute of the race: sounds off posts %d left, %d right; the walls' echo %.3f left, %.3f right on the mean\n", g_side[0].posts, g_side[1].posts,
                g_side[0].sum / g_steps, g_side[1].sum / g_steps);
    g_steps = 0;
    for (Side &side : g_side) side.posts = 0, side.sum = 0;
}

} // namespace
} // namespace game

using namespace game;

void HOOK_UpdateEngineReflection__18BasePlayerCarSoundfUsf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 sound = c.r[4].w[0];
    orig(c);
    const u32 car = sound && wanted() ? LW(sound + kSoundsCar) : 0, walls = car ? LW(sound + kWalls) : 0;
    if (!walls) return;
    gather(c, walls, car + kCarPlace);
    const u32 posts = look(car, walls);
    if (!posts || read_float(car + kCarSpeed) < kSlowest) return;
    for (u32 s = 0; s < 2; s++)
        if (posts >> s & 1) SW(sound + kFlags + s * 4, 1), g_side[s].posts++;
}

void HOOK_UpdateReverbAreas__10SoundScape(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    const bool on = wanted(), tunnel = LW(var::ReverbOn);           // in a tunnel its own echo, the same in both ears
    if (!on && g_side[0].echo == 0 && g_side[1].echo == 0) return;
    const float games_own = read_float(var::ReverbVolume);
    int volume[2];
    for (u32 s = 0; s < 2; s++) {
        Side &side = g_side[s];
        const float target = on && !tunnel ? side.target : 0;
        side.echo += (target - side.echo) * (side.echo < target ? kRise : kFall);
        if (side.echo < 0.001f) side.echo = 0;
        side.sum += side.echo;
        volume[s] = static_cast<int>(std::max(side.echo, games_own) * kFull);
    }
    if (LB(var::m_nChannels) < 2) volume[0] = volume[1] = std::max(volume[0], volume[1]);
    if (on) log_minute();
    if (volume[0] == g_sent[0] && volume[1] == g_sent[1] && games_own == g_games_own) return;
    for (u32 core = 0; core < 2; core++) call(fn::SOUND_SetEffectMasterVolume, {core, static_cast<u32>(volume[0]), static_cast<u32>(volume[1])});
    g_sent[0] = volume[0], g_sent[1] = volume[1], g_games_own = games_own;
}
