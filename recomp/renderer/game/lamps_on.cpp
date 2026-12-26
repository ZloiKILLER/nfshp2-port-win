// Extras, Headlights Always On: every racer's and policeman's lamps are lit on any track, and the cars' in the car selection.
//
// The game has this for its evening tracks: there every headlight has its lit picture and three quarters of its glow. It asks the track's
// time of day in two places of a car's drawing and nowhere else in it, so that a car drawn with an evening's time of day is lit by the
// game's own rules: a broken lamp stays dark, the police's flash. The tail lights it lights on braking only. With the row on they have a glow
// all the time, as strong as the traffic's have in the game, and the braking adds to it; their picture is the game's and is lit on braking.
//
// In the car selection there is no car to ask, and the game has two switches for it, which nothing in it sets. The floor's reflection gets the
// lit pictures without the glows: those know nothing of the floor.
//
// It is the picture alone: no light falls on the road, and nothing in the race goes by it, so the row counts at once. The traffic has lamps
// of its own rules. The disc's demos stay as they are.
#include "game/lamps_on.h"

#include <algorithm>

#include "game/race_rules.h"

namespace game {
namespace {

constexpr u32 kTimeOfDay = 68, kEvening = 2;                    // TrackInfo::TimeOfDay
constexpr u32 kControls = 44, kBrake = 536;                     // Car::pCarDriver, CarDriver::Brake
constexpr u32 kRearLit = 2;                                     // Render's force_light_state
constexpr float kFrontGlow = 0.75f, kRearGlow = 0.7f, kBraking = 0.05f, kBrakeGlow = 16.0f;        // all four are the game's
constexpr u32 kFront[] = {0xacec665c, 0x4ae7f96f}, kRear[] = {0x7efcf06f, 0x34970013, 0x5f09c5e2};

enum class Where { elsewhere, race, showroom, floor };
Where g_where = Where::elsewhere;
float g_rear = 0;                                               // the race's car now drawn: its tail lights' glow

template <size_t N> bool among(const u32 (&names)[N], u32 name) { return std::find(names, names + N, name) != names + N; }

} // namespace

LitLamps::LitLamps(Ctx &c, u32 info)
{
    const u32 car = info ? LW(info) : 0, track = LW(var::CurrentTrackInfo);
    if (!g_cfg.lamps_on || !car || !track || !in_race() || in_demo()) return;
    if (const u32 type = driver_type(car); !type || type == kDriverTraffic) return;
    const u32 controls = LW(car + kControls);
    const float brake = controls ? read_float(controls + kBrake) : 0;
    was_rear_ = g_rear;
    g_rear = std::min(kRearGlow + (brake > kBraking ? brake * kBrakeGlow : 0), 1.0f);
    g_where = Where::race;
    time_of_day_ = track + kTimeOfDay;
    was_ = static_cast<u16>(LH(time_of_day_));
    SH(time_of_day_, kEvening);
    c.r[11].d[0] = c.r[11].w[0] | kRearLit;
}

LitLamps::~LitLamps()
{
    if (!time_of_day_) return;
    SH(time_of_day_, was_);
    g_where = Where::elsewhere, g_rear = was_rear_;
}

float lamp_glow(u32 lamp, float strength)
{
    if (g_where == Where::elsewhere) return strength;
    const bool front = among(kFront, lamp), rear = among(kRear, lamp);
    if (!front && !rear) return strength;
    if (g_where == Where::floor) return 0;
    if (g_where == Where::race) return rear ? std::min(strength, g_rear) : strength;
    return std::min(strength, front ? kFrontGlow : kRearGlow);
}

} // namespace game

using namespace game;

void HOOK_RenderFrontEndCar__FP13CarRenderInfoP5eViewP8bVector3P8bMatrix4T3T3iiUii(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_cfg.lamps_on) return orig(c);
    const bool reflection = c.r[11].w[0] != 0;
    const u32 front = LW(var::ForceHeadlightsOn), rear = LW(var::ForceBrakelightsOn);
    const Where was = g_where;
    g_where = reflection ? Where::floor : Where::showroom;
    SW(var::ForceHeadlightsOn, 1), SW(var::ForceBrakelightsOn, 1);
    orig(c);
    SW(var::ForceHeadlightsOn, front), SW(var::ForceBrakelightsOn, rear);
    g_where = was;
}
