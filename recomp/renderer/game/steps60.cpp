// The race at 60 steps a second gives what it gives at the PS2's 30.
//
// Most of the game goes by the time a step took, so twice the steps of half the length come to the same. What does not is here: the
// clock, whose 1/4000 s are rounded once a step; the length of a step, held to 1/60 s from below; and all that the game does "once a
// step" without asking how long the step was: the cops' decisions and the delay of their eyes, the ease of a sound, a puff of smoke, a
// check every eighth loop.
//
// All of it goes by one count. The world's steps are taken in pairs: a step of one field of the screen opens a step of the PS2's, the
// next one closes it; a step of two fields or more is a whole one. "Once a step" is then once a pair, at its first or its second half,
// whichever has what the PS2's step has at that point. The pair, the clock's part in it and the count are kept with every snapshot of a
// race, and a replay goes on from them.
//
// At 30, and in the attract demo (a PS2 recording), every step is a whole one and the game's functions run untouched.
#include "game/steps60.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>

#include "game/ferns.h"

namespace game {
namespace {

// ---- where things are (offsets from gp) ----

constexpr u32 kWorldLoopCounter = 19552, kWorldTimeElapsed = 19560, kWorldTimeSeconds = 19572, kWorldTimer = 19576;
constexpr u32 kRealTimeElapsedError = 19584, kRealTimeElapsedQuantized = 19592, kRealTimeElapsed = 19596, kRealTimer = 19608;
constexpr u32 kJoylogReplaying = 20668, kRaceCoordinator = 22216, kCurrentWorld = 22120;
constexpr u32 kWorldTimeScale = 388;
constexpr u32 kDemo = 9;                // RCSTATE_REPLAY_DEMO_MODE

constexpr float kTicks = 4000.0f;       // a Timer's in a second
constexpr float kQuanta = 3600.0f;      // the game counts a step's length in these parts of a second
constexpr int kFieldQuanta = 60;

u32 gp_of(const Ctx &c) { return c.r[28].w[0]; }
int timer_ticks(float seconds) { return static_cast<int>(seconds * kTicks + 0.5f); }           // Timer::SetTime
int quanta(float seconds) { return static_cast<int>(seconds * kQuanta + 0.5f); }               // GetQuantizedRealTimeElapsed

bool race_at_60(u32 gp)
{
    const u32 race = LW(gp - kRaceCoordinator);
    return pc_world_rate() > 30 && race && LW(race) != kDemo;
}

// ---- the pairs ----

// The world's clock and the loop's are counted the same way: `fields` more of the screen have gone by.
struct Pair {
    bool pending = false;               // a first half waits for its second
    float seconds = 0;                  // that half's length
    int ticks = 0;                      // what the clock was given for it

    // The step's place among the PS2's steps, and how many ticks of the clock it is worth: a PS2's step is rounded to them once, so a
    // second half gets what is left of the whole.
    Ps2Step take(int fields, float step_seconds, int &worth)
    {
        Ps2Step step;
        step.on = true;
        worth = 0;
        float rest = step_seconds;
        int left = fields;
        step.opens = step.closes = false;
        if (pending) {
            const float mine = step_seconds / static_cast<float>(fields);
            worth += timer_ticks(seconds + mine) - ticks;
            *this = {};
            step.closes = true;
            rest -= mine, --left;
        }
        if (left == 1) {
            pending = true, seconds = rest, ticks = timer_ticks(rest);
            worth += ticks;
            step.opens = true;
        } else if (left > 1) {
            worth += timer_ticks(rest);
            step.opens = step.closes = true;
        }
        step.part = fields == 1 ? 0.5f : 1.0f;
        return step;
    }
};

struct World {
    Ps2Step step;
    Pair pair;
    int worth = 0;
    s64 count = -1, before = -1;
    float half_seconds = 0;             // the length of the step before when that was half a step, else 0
    float seconds = 0;                  // this step's
    u32 sideways = 0;                   // the cars (bits, by their places in the world's table) the first half moved sideways as cops
};
World g_world;

struct Loop {
    Ps2Step step;
    Pair pair;
    int worth = 0;
    int owed = 0;                       // quanta of a pair its second half has yet to give
    u32 fields_seen = 0;
};
Loop g_loop;

} // namespace

const Ps2Step &world_step() { return g_world.step; }
const Ps2Step &loop_step() { return g_loop.step; }
s64 ps2_steps() { return g_world.count; }
s64 ps2_steps_before() { return g_world.before; }

PeriodicChecks::PeriodicChecks(const Ctx &c, bool due) : at_(gp_of(c) - kWorldLoopCounter), was_(LW(at_))
{
    constexpr u32 kNobodys = 2;         // n % 60, n % 120, (n + 7) % 32, (n + 77) % 128, (n + 3) % 8, (n + 3) % 4: none of them is 0
    if (g_world.step.on) SW(at_, due ? static_cast<u32>(std::max<s64>(g_world.count, 0)) : kNobodys);
}
PeriodicChecks::~PeriodicChecks() { SW(at_, was_); }

namespace {

// ---- what a step leaves for the one after it: a car's bumps and its change of speed in the first half ----

struct CarHalf {
    u32 car = 0;
    s64 step = -1;
    std::array<float, 4> bottom_out{};
    std::array<float, 3> acceleration{};
};
std::array<CarHalf, 16> g_halves;

constexpr u32 kCarMode = 36, kCarAcceleration = 128, kCarBottomOut = 816;
constexpr u32 kOnBelt = 6;              // BELT_MOVEMENT

// A second half's vector made the whole step's: `first` is what the first half had in its place, the two lengths are the halves'.
void mean_of_halves(u32 at, const float first[3], float before, float now)
{
    for (u32 i = 0; i < 3; ++i) write_float(at + i * 4, (first[i] * before + read_float(at + i * 4) * now) / (before + now));
}

CarHalf *first_half_of(u32 car)
{
    for (CarHalf &h : g_halves)
        if (h.car == car && h.step == g_world.count) return &h;
    return nullptr;
}

void keep_first_half(u32 car)
{
    CarHalf *slot = &g_halves[0];
    for (CarHalf &h : g_halves) {
        if (h.car == car) {
            slot = &h;
            break;
        }
        if (h.step < slot->step) slot = &h;
    }
    slot->car = car, slot->step = g_world.count;
    read_floats(car + kCarBottomOut, slot->bottom_out.data(), 4);
    read_floats(car + kCarAcceleration, slot->acceleration.data(), 3);
}

} // namespace

// While it lives in a second half, a car's bumps on its springs are those of the whole step: the first half's are with them.
class WholeStepBumps {
public:
    explicit WholeStepBumps(u32 car) : car_(car)
    {
        const CarHalf *first = g_world.step.second_half() ? first_half_of(car) : nullptr;
        if (!first) return;
        on_ = true;
        read_floats(car + kCarBottomOut, was_.data(), 4);
        for (u32 i = 0; i < 4; ++i) write_float(car + kCarBottomOut + i * 4, was_[i] + first->bottom_out[i]);
    }
    ~WholeStepBumps()
    {
        if (on_)
            for (u32 i = 0; i < 4; ++i) write_float(car_ + kCarBottomOut + i * 4, was_[i]);
    }
    WholeStepBumps(const WholeStepBumps &) = delete;
    WholeStepBumps &operator=(const WholeStepBumps &) = delete;

private:
    u32 car_;
    bool on_ = false;
    std::array<float, 4> was_{};
};

} // namespace game

using namespace game;

// ---- the length of a loop ----

// PrepareRealTimestep makes the step's length from the time the loop took by the ticker: times 1.0167, what the rounding left over the
// loop before added, held between one field and three. At 30 the time is two fields, far from either end. At 60 it is one, at the lower
// end itself: every loop that comes a hair early is made longer and none is made shorter, and the world runs up to 1.4 % ahead of time.
// The loops themselves go by the screen's fields (eDisplayFrame waits for one), so at 60 the length is taken from the fields that
// went by: for two of them what the PS2 has for its loop of two, half of it now and the rest with the next.
void HOOK_PrepareRealTimestep__Ff(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = gp_of(c);
    const float left_over = read_float(gp - kRealTimeElapsedError);
    const u32 now = LW(var::PreviousVBLCount);
    const int fields = static_cast<int>(std::clamp<u32>(now - g_loop.fields_seen, 1, 3));
    g_loop.fields_seen = now;
    orig(c);
    if (!race_at_60(gp) || !LW(var::InGameFlag) || LW(gp - kJoylogReplaying)) {
        const u32 seen = g_loop.fields_seen;
        g_loop = {};
        g_loop.fields_seen = seen;
        return;
    }
    constexpr double kField = 16683e-6 * (294912000.0 / 300000000.0) * 1.0167;     // as the game's ticker and its factor have it
    float error = left_over;
    const auto whole = [&error](int count) {        // PrepareRealTimestep for a loop of so many fields
        const float seconds = std::clamp(static_cast<float>(kField * count) + error, 1.0f / 60.0f, 3.0f * (1.0f / 60.0f));
        const int q = quanta(seconds);
        error = seconds - static_cast<float>(timer_ticks(static_cast<float>(q) * (1.0f / kQuanta))) * (1.0f / kTicks);
        return q;
    };
    int q = 0, left = fields;
    if (g_loop.pair.pending) q += g_loop.owed, g_loop.owed = 0, --left;
    if (left == 1) {
        const int both = whole(2), half = (both + 1) / 2;
        q += half, g_loop.owed = both - half;
    } else if (left > 1) {
        q += whole(left);
    }
    const float seconds = static_cast<float>(q) * (1.0f / kQuanta);
    g_loop.step = g_loop.pair.take(fields, seconds, g_loop.worth);
    write_float(gp - kRealTimeElapsedError, error);
    SW(gp - kRealTimeElapsedQuantized, static_cast<u32>(q));
    write_float(gp - kRealTimeElapsed, seconds);
}

// ---- the clocks ----

// A Timer is a whole number of 1/4000 s, and a loop's length is rounded to it before it is added. A PS2's step of 1/30 s is 133 for
// 133.3; two halves of it are 67 and 67. So the race's clock ran 0.5 % faster than the cars at 60, a second in three and a half minutes.
// Here the second half gets what is left of the whole step's 133.
void HOOK_AdvanceRealTime__Fv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 at = gp_of(c) - kRealTimer, was = LW(at);
    orig(c);
    if (g_loop.step.on) SW(at, was + static_cast<u32>(g_loop.worth));
}

void HOOK_ResetWorldTime__Fv(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    g_world = {};
    g_halves = {};
}

void HOOK_PrepareWorldTimestep__Ff(Ctx &c, void (*orig)(Ctx &))
{
    const float elapsed = c.f[12].f;
    const u32 gp = gp_of(c), world = LW(gp - kCurrentWorld);
    orig(c);
    if (elapsed == 0.0f) return;                    // a pause: the step that was stays as it was
    g_world.before = g_world.count;
    g_world.half_seconds = g_world.step.half() ? g_world.seconds : 0.0f;
    g_world.seconds = elapsed;
    if (!world || !race_at_60(gp)) {
        g_world.step = {};
        g_world.pair = {};
        ++g_world.count;
        return;
    }
    // slowed time (World::SetTimeScale) shortens the step, not its fields
    const float scale = read_float(world + kWorldTimeScale);
    const int fields = std::clamp((quanta(scale > 0.0f ? elapsed / scale : elapsed) + kFieldQuanta / 2) / kFieldQuanta, 1, 3);
    g_world.step = g_world.pair.take(fields, elapsed, g_world.worth);
    if (g_world.step.opens) ++g_world.count, g_world.sideways = 0;
}

void HOOK_AdvanceWorldTime__Fv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = gp_of(c), was = LW(gp - kWorldTimer);
    const bool moves = read_float(gp - kWorldTimeElapsed) != 0.0f;
    orig(c);
    if (!moves || !g_world.step.on) return;
    const u32 now = was + static_cast<u32>(g_world.worth);
    SW(gp - kWorldTimer, now);
    write_float(gp - kWorldTimeSeconds, static_cast<float>(static_cast<s32>(now)) * (1.0f / kTicks));
}

// What a replay goes on from, kept with each snapshot of the race (pcplatform.cpp: HOOK_TakeSnapshot, HOOK_RestoreSnapshot).
std::array<u32, 8> steps60_state()
{
    std::array<u32, 8> s{};
    const s64 count = g_world.count;
    memcpy(&s[0], &count, 8);
    s[2] = g_world.pair.pending;
    memcpy(&s[3], &g_world.pair.seconds, 4);
    memcpy(&s[4], &g_world.pair.ticks, 4);
    const float half = g_world.step.half() ? g_world.seconds : 0.0f;
    memcpy(&s[5], &half, 4);
    s[6] = g_world.sideways;
    return s;
}

void steps60_restore(const std::array<u32, 8> &s)
{
    g_world = {};
    memcpy(&g_world.count, &s[0], 8);
    g_world.pair.pending = s[2] != 0;
    memcpy(&g_world.pair.seconds, &s[3], 4);
    memcpy(&g_world.pair.ticks, &s[4], 4);
    memcpy(&g_world.seconds, &s[5], 4);
    g_world.sideways = s[6];
    // the step before is over: only whether it was half a one is asked of it, and how long that was
    if (g_world.seconds > 0.0f) g_world.step = {true, g_world.pair.pending, !g_world.pair.pending, 0.5f};
    g_world.before = g_world.count;
    g_halves = {};
}

// ---- the cops ----

// A cop aims by the speed its target had 0.65 s before (tNearFollowTarget: the last 30 steps' speeds and lengths). Thirty steps of 1/60 s
// are half a second: the delay was never reached and the cop knew the speed as it is now. Here the first half makes the whole step's entry
// and the second none: the thirty are the PS2's.
void HOOK_Update__17tNearFollowTargetRC8bVector2T1f(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_world.step.second_half() || LW(c.r[5].w[0]) == 0) {
        if (g_world.step.half()) c.f[12].f *= 2.0f;
        return orig(c);
    }
    u8 position[8];
    memcpy(position, host(c.r[6].w[0]), 8);
    memcpy(host(c.r[4].w[0]), position, 8);
    c.r[2].d[0] = c.r[4].d[0];
}

// What a cop in a chase does next, follow, flank, bump or get ahead, it decides anew every step, with a draw of the dice in some of the
// states. Once a PS2's step, at its beginning. One that bumps or blocks also asks for its place beside the target to come at 100 m/s, and
// tAICop::Think goes back to 6 and 3 after each step: so the second half is given the 100 again.
void HOOK_DoHotPursuitLogic__6tAICop(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kLogicSubState = 20, kOffsetRate = 64, kBump = 8, kBlock = 9;
    constexpr float kAtOnce = 100.0f;
    if (!g_world.step.second_half()) return orig(c);
    const u32 self = c.r[4].w[0], state = LW(self + kLogicSubState);
    if (state != kBump && state != kBlock) return;
    write_float(self + kOffsetRate, kAtOnce);
    write_float(self + kOffsetRate + 4, kAtOnce);
}

// Whether a trap is set for a speeder is drawn every step once its timer is out; the timer goes by the world's step, here by the whole.
void HOOK_SpawnSpeedTraps__11tCopManager(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_world.step.half()) return orig(c);
    if (g_world.step.second_half()) return;
    const u32 at = gp_of(c) - kWorldTimeElapsed;
    const float elapsed = read_float(at);
    write_float(at, elapsed * 2.0f);
    orig(c);
    write_float(at, elapsed);
}

static u32 car_bit(const Ctx &c, u32 car)
{
    const u32 world = LW(gp_of(c) - kCurrentWorld), count = LW(world + 28);
    for (u32 i = 0; i < count && i < 32; ++i)
        if (LW(world + 44 + i * 4) == car) return 1u << i;
    return 0;
}

// CopMover::Move takes the car from the speed it has to the speed wanted in one step, whatever the step's length, within the limits of the
// pull and of how fast the sideways pull may change (150 m/s2 a second). At half the step the pull asked for the same error is twice as
// strong against the same limit of its change, and the car swings from side to side of its line where at 30 it settles. So at the first
// half the pull is worked out as for the whole step, the sideways part with its limits; the second half goes on with that sideways part.
void HOOK_Move__8CopMoverf(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kCar = 8, kSideways = 32, kDesiredSpeed = 48, kDesiredVelocity = 80, kMode = 116;
    constexpr u32 kCarVelocity = 112, kCarForwardSpeed = 960;
    constexpr float kMostSideways = 35.0f, kMostChange = 150.0f;
    const u32 self = c.r[4].w[0], mode = LW(self + kMode), car = LW(self + kCar);
    const float step = c.f[12].f;
    const Ps2Step &world = g_world.step;
    if (!world.half() || step <= 0.0f || mode > 1) return orig(c);

    if (mode == 0) {                                // it steers: only the speed along the car is wanted
        if (world.second_half()) return orig(c);
        const float wanted = read_float(self + kDesiredSpeed), have = read_float(car + kCarForwardSpeed);
        const float halfway = have + (wanted - have) * 0.5f;
        write_float(self + kDesiredSpeed, halfway);
        orig(c);
        const float after = read_float(self + kDesiredSpeed);       // the function holds it to the car's top speed
        write_float(self + kDesiredSpeed, after < halfway ? std::min(after, wanted) : wanted);
        return;
    }
    const core::Vec3 v = read_vec3(car + kCarVelocity);
    const float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    const u32 bit = car_bit(c, car);
    if (speed < 0.01f || (world.second_half() && !(g_world.sideways & bit))) return orig(c);        // no first half of this kind before it
    float wanted[2], side[2];
    read_floats(self + kDesiredVelocity, wanted, 2);
    read_floats(self + kSideways, side, 2);
    const float n[2] = {v.x / speed, v.y / speed}, whole = world.first_half() ? step * 2.0f : step;
    const float pull[2] = {(wanted[0] - v.x) / whole, (wanted[1] - v.y) / whole};
    const float along = pull[0] * n[0] + pull[1] * n[1];
    if (world.first_half()) {
        float now[2] = {pull[0] - along * n[0], pull[1] - along * n[1]};
        const float much = std::hypot(now[0], now[1]);
        if (much > kMostSideways) now[0] *= kMostSideways / much, now[1] *= kMostSideways / much;
        float change[2] = {now[0] - side[0], now[1] - side[1]};
        const float by = std::hypot(change[0], change[1]), most = kMostChange * whole;
        if (by > most) change[0] *= most / by, change[1] *= most / by;
        side[0] += change[0], side[1] += change[1];
        write_float(self + kSideways, side[0]);
        write_float(self + kSideways + 4, side[1]);
        g_world.sideways |= bit;
    }
    write_float(self + kDesiredVelocity, v.x + (along * n[0] + side[0]) * step);
    write_float(self + kDesiredVelocity + 4, v.y + (along * n[1] + side[1]) * step);
    orig(c);
    write_float(self + kDesiredVelocity, wanted[0]);
    write_float(self + kDesiredVelocity + 4, wanted[1]);
}

// ---- the helicopter ----

// It turns by the angle its sideways pull gives in one step, once more times the step: half the step was a quarter of the turn, so half
// as fast. The pull of the whole step gives the PS2's turn. Off the edge of its map it tries 5 degrees to the side at a time, up to
// three times a step, and thinks anew at the next step; the tries are halved with the step and the thinking waits for the whole one.
void HOOK_MoveChopper__7Chopperf(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_world.step.half()) return orig(c);
    const u32 at = c.r[4].w[0] + 920;               // Acceleration.y
    const float pull = read_float(at);
    write_float(at, pull * 2.0f);
    orig(c);
    write_float(at, pull);
}

void HOOK_SubtractFromYaw__7Chopperf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 from = c.r[31].w[0];
    if (from == 0x1ea1d8 || from == 0x1ea1f0) c.f[12].f *= g_world.step.part;
    orig(c);
}

void HOOK_Fly__7Chopperf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 think = c.r[4].w[0] + 720;            // TimeUntilThink: 0 when a miss asks for it
    if (g_world.step.second_half() && read_float(think) == 0.0f) write_float(think, c.f[12].f);
    orig(c);
}

// Its dust starts anew at every call, the first grain at once: two calls of half the time gave a third more of it. Once a PS2's step, at its
// end, for the whole of its time.
void HOOK_TriggerDustEmitter__7Chopperf(Ctx &c, void (*orig)(Ctx &))
{
    if (g_world.step.first_half()) return;
    if (g_world.step.second_half()) c.f[12].f += g_world.half_seconds;
    orig(c);
}

// ---- the racers ----

// The pedals move by what the speed's error asks, a quarter of their way at most, each step: by half of it in half a step (worked out
// here as the function does, since at the end of a pedal's way its answer no longer tells how much was asked). Within the tolerance both
// are let go at once, at 30 too.
void HOOK_CalcThrottleAndBrake__12PsychoDriverPfT1(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], throttle = c.r[5].w[0], brake = c.r[6].w[0];
    const float had = read_float(self + 532) - read_float(self + 536);
    orig(c);
    if (!g_world.step.half()) return;
    const float t = read_float(throttle), b = read_float(brake);
    if (t == 0.0f && b == 0.0f) return;
    const u32 error = LW(self + 612), gp = gp_of(c);
    const float asked = read_float(error + 32) * read_float(gp - 31576) + std::clamp(read_float(error + 24), -2.0f, 2.0f) * read_float(gp - 31572) +
                        read_float(error + 4) * read_float(gp - 31568);
    const float now = std::clamp(had + std::clamp(asked, -0.25f, 0.25f) * g_world.step.part, read_float(gp - 31564), 1.0f);
    write_float(throttle, std::max(now, 0.0f));
    write_float(brake, std::max(-now, 0.0f));
}

// A racer far from the players rides a belt laid along its line (BeltMover). Where the road falls away ahead of it the belt gives it up:
// Move sets a clock, and the racer's next Think puts it back on its wheels while the clock runs. On the PS2 it has had a whole step on the
// belt by then. Given up after half of one, again and again, racers kept their line worse: 1.3 m off it against 0.8 at 30, and the traffic had
// to dodge them half as often again. So a second half does not see the clock yet. (game_fixes.cpp has the hook)
void steps60_racer_thinks(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kOffBeltTimer = 568;
    const u32 at = c.r[4].w[0] + kOffBeltTimer, left = LW(at);
    if (!g_world.step.second_half() || !left || LW(LW(c.r[4].w[0]) + kCarMode) != kOnBelt) return orig(c);
    SW(at, 0);
    orig(c);
    if (!LW(at)) SW(at, left);
}

// On the belt a car's speed and its turn are how far it came and how far it turned in the step, and from them the next belt is laid and the
// wheels go on: at a second half those of the whole step. What the first half left in the car is its own share of them. (game_fixes.cpp)
void steps60_belt(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kCar = 8, kTime = 12, kVelocity = 112, kTurn = 208, kForwardSpeed = 960, kSpeed = 964;
    const u32 self = c.r[4].w[0], car = LW(self + kCar);
    const float before = g_world.half_seconds, now = c.f[12].f;
    if (!g_world.step.second_half() || before <= 0.0f || now <= 0.0f || read_float(self + kTime) <= 0.0f) return orig(c);     // laid just now
    float velocity[3], turn[3];
    read_floats(car + kVelocity, velocity, 3);
    read_floats(car + kTurn, turn, 3);
    orig(c);
    mean_of_halves(car + kVelocity, velocity, before, now);
    mean_of_halves(car + kTurn, turn, before, now);
    const core::Vec3 v = read_vec3(car + kVelocity);
    const float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    write_float(car + kSpeed, speed);
    write_float(car + kForwardSpeed, speed);
}

// The others guess where the player is going by the mean of his last eight steps' sideways speed (RealController +40): 0.27 s of them. At 60
// it is the mean of the same time, as the racers' own means are (game_fixes.cpp: average_by_time).
void HOOK_CalculateLateralPostionAndVelocityWRTDrivingLine__14RealControllerPfT1fP10TrackRouteP15TrackRoutePoint(Ctx &c, void (*orig)(Ctx &))
{
    void average_by_time(Ctx &c, u32 average);
    if (const u32 mean = LW(c.r[4].w[0] + 40)) average_by_time(c, mean);
    orig(c);
}

// How many laps a second a racer makes, for the results of those who have not come in yet: two thirds of each step's go into it. Half a
// step's go by the root of the third that is left. (traffic.cpp has the hook)
void steps60_lap_counts(Ctx &c, void (*orig)(Ctx &))
{
    const u32 at = c.r[4].w[0] + 24, gp = gp_of(c);
    const float was = read_float(at);
    orig(c);
    if (!g_world.step.half() || read_float(gp - kWorldTimeElapsed) <= 0.0f) return;
    const float kept = read_float(gp - 31460), rate = (read_float(at) - was * kept) / read_float(gp - 31456);
    const float half = std::sqrt(kept);
    write_float(at, was * half + rate * (1.0f - half));
}

// ---- dust, smoke, bumps, blinking ----

// The effects under a car's wheels are set off once a step: a puff, a spark, a splash each. Once a PS2's step, at its end, for the bumps
// of both halves.
void HOOK_TriggerCarTerrainEffects__3Carf(Ctx &c, void (*orig)(Ctx &))
{
    if (g_world.step.first_half()) return;
    const WholeStepBumps bumps(c.r[4].w[0]);
    const PeriodicChecks checks(c, true);
    orig(c);
}

// (phase.cpp and pcplatform.cpp have the hooks of these two for reasons of their own)
void steps60_finish_movement(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kDriverInfo = 20, kDriverKind = 8, kTurnsChange = 224;
    constexpr u32 kRacer = 2, kTraffic = 3;
    const u32 car = c.r[4].w[0];
    const float before = g_world.half_seconds, now = c.f[12].f;
    // Racers and traffic foresee whom they will hit by the change of their speed over the last step (DriveTarget::BlendWithCurrentAcceleration,
    // FillWithCurrentAcceleration). The traffic steers by jerks, a turn every few steps, and over half a step a jerk is twice as large: at 60
    // it saw hits that were not to come and dodged 8 % more often. So theirs is the whole step's; nobody asks for it in between. What the
    // first half had is in the car, where a replay's snapshot keeps it. A car on the belt has its speed by the whole step too (steps60_belt).
    // The player's stays the step's own: his camera and its shake have their own part.
    const u32 driver = LW(car + kDriverInfo), kind = driver ? LW(driver + kDriverKind) : 0;
    const bool whole = g_world.step.second_half() && before > 0.0f && now > 0.0f
                       && (kind == kRacer || kind == kTraffic || LW(car + kCarMode) == kOnBelt);
    float change[3], turns_change[3];
    if (whole) read_floats(car + kCarAcceleration, change, 3), read_floats(car + kTurnsChange, turns_change, 3);
    {
        const PeriodicChecks checks(c, g_world.step.closes);
        orig(c);
    }
    if (whole) mean_of_halves(car + kCarAcceleration, change, before, now), mean_of_halves(car + kTurnsChange, turns_change, before, now);
    if (g_world.step.first_half()) keep_first_half(car);
}

void steps60_rumble(Ctx &c, void (*orig)(Ctx &))
{
    const WholeStepBumps bumps(c.r[4].w[0]);
    orig(c);
}

// The camera behind a car follows its turns by a factor that comes and goes with the wheels' touch, 0.24316 a step whatever its length
// (DriveCameraMover::Update): half a step is given half of it. The game adds the whole on top of what it finds, so it finds that much less.
// The two views in the car have no such factor and leave it as it is.
void steps60_drive_camera(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kCar = 112, kTouchingGroundFactor = 176, kWheelsDown = 956;
    constexpr float kStep = 0.24316f;
    const u32 mover = c.r[4].w[0], car = mover ? LW(mover + kCar) : 0;
    if (!g_world.step.half() || !car) return orig(c);
    const float was = read_float(mover + kTouchingGroundFactor), way = static_cast<s32>(LW(car + kWheelsDown)) >= 3 ? 1.0f : -1.0f;
    const float given = was - way * kStep * (1 - g_world.step.part);
    write_float(mover + kTouchingGroundFactor, given);
    orig(c);
    if (read_float(mover + kTouchingGroundFactor) == given) write_float(mover + kTouchingGroundFactor, was);        // not asked for
}

// The camera shakes by the car's change of speed over the step. A hit's falls into one step, and over half the time it is twice as large:
// the shake goes by the whole step's.
void HOOK_MaybeCameraShake__3Car(Ctx &c, void (*orig)(Ctx &))
{
    if (g_world.step.first_half()) return;
    const u32 at = c.r[4].w[0] + kCarAcceleration;
    const CarHalf *first = g_world.step.second_half() ? first_half_of(c.r[4].w[0]) : nullptr;
    if (!first) return orig(c);
    float now[3];
    read_floats(at, now, 3);
    for (u32 i = 0; i < 3; ++i) write_float(at + i * 4, (now[i] + first->acceleration[i]) * 0.5f);
    orig(c);
    for (u32 i = 0; i < 3; ++i) write_float(at + i * 4, now[i]);
}

void HOOK_SmokeableThink__Fv(Ctx &c, void (*orig)(Ctx &))
{
    const PeriodicChecks checks(c, g_world.step.opens);
    orig(c);
}

// A thing by the road that is about to go blinks by the count's last bit: seen for a step, gone for a step.
void HOOK_Move__9Smokeablef(Ctx &c, void (*orig)(Ctx &))
{
    ferns_body_moves(c.r[4].w[0]);
    const PeriodicChecks checks(c, true);
    orig(c);
}

// A spike belt that is about to go does the same by its pieces' own flags, turned over at every step: a second half leaves them as the first
// one made them. Its clocks go by the time.
void HOOK_Update__11tSpikeStrip(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kIsBlinking = 28, kPieces = 40, kFirstPiece = 48, kPiece = 112, kEnabled = 12, kMostPieces = 20;
    const u32 belt = c.r[4].w[0];
    const u32 pieces = g_world.step.second_half() && LW(belt + kIsBlinking) ? std::min(LW(belt + kPieces), kMostPieces) : 0;
    std::array<u32, kMostPieces> shown{};
    for (u32 i = 0; i < pieces; ++i) shown[i] = LW(belt + kFirstPiece + i * kPiece + kEnabled);
    orig(c);
    for (u32 i = 0; i < pieces; ++i) SW(belt + kFirstPiece + i * kPiece + kEnabled, shown[i]);
}

// A car that was put back on the road blinks by the pictures' count (RenderCars; phase.cpp has its hook): what the PS2's would be, or -1
// for the game's own.
long long steps60_blink() { return g_world.step.on ? std::max<s64>(g_world.count, 0) : -1; }

// How much a moment of a race is worth for the replay's best scenes: added up each step, or each eighth, that it lasts.
void HOOK_RegisterInterestingEvent__13ReplayManagerfPCc(Ctx &c, void (*orig)(Ctx &))
{
    const u32 from = c.r[31].w[0];
    const bool by_steps = from - 0x1335c0 < 580 || from - 0x13bb40 < 512 || from - 0x13be18 < 112;      // ferns; the handbrake, twice
    if (g_world.step.on && by_steps) c.f[12].f *= 0.5f;
    orig(c);
}

// ---- sounds ----

// The sounds are set once a loop, and what they ease toward they come nearer by so much a call. The menus are at 60 on the PS2 too; a race
// is not, its pause neither. All the callers are such an ease: the engine's level and revs, the tyres, the room's echo, the music's
// volume, a broken siren; and the revs of the cars that are not driven by the physics, made with the world's step.
void HOOK_smooth__H1Zf_X01X01X01_X01(Ctx &c, void (*orig)(Ctx &))
{
    const bool revs = c.r[31].w[0] - 0x132b00 < 576;                    // Car::ComputeFakeRPM
    c.f[14].f *= revs ? g_world.step.part : g_loop.step.part;
    orig(c);
}

void HOOK_smooth__H1Zf_X01X01X01X01_X01(Ctx &c, void (*orig)(Ctx &))
{
    c.f[14].f *= g_loop.step.part;
    c.f[15].f *= g_loop.step.part;
    orig(c);
}

void HOOK_smooth__H1Zs_X01X01X01_X01(Ctx &c, void (*orig)(Ctx &))
{
    if (g_loop.step.half()) {                       // 15 of 127 a call, in whole numbers: 8 and 7
        const s32 by = static_cast<s16>(c.r[6].w[0]);
        c.r[6].d[0] = static_cast<u64>(static_cast<s64>(g_loop.step.opens ? by - by / 2 : by / 2));
    }
    orig(c);
}

// The pedal as the engine's sound has it: half of what is left up, an eighth down, in whole numbers. Once a PS2's loop.
void HOOK_RampThrottle__17PlayerEngineSound(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_loop.step.second_half()) orig(c);
}

// A broken engine misses: a draw each loop, and for that loop the level is halved. Drawn once a PS2's loop and held for the whole of it.
void HOOK_UpdateCarDamage__17PlayerEngineSoundfUsf(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kLevel = 462;                     // ControllerLevelTarget
    static std::array<u32, 2> missed{};             // the sounds whose level the first half cut
    const u32 self = c.r[4].w[0], at = self + kLevel;
    if (g_loop.step.second_half()) {
        for (const u32 m : missed)
            if (m == self) SH(at, static_cast<u16>(static_cast<s16>(static_cast<s16>(LH(at)) * 0.5f)));
        return;
    }
    const u32 level = LH(at) & 0xffff;
    orig(c);
    const bool cut = (LH(at) & 0xffff) != level;
    for (u32 &m : missed)
        if (m == self) m = 0;
    if (cut) (missed[0] ? missed[1] : missed[0]) = self;
}

// The engine of a car that is not the player's: a gear change is six loops of a table (how fast the pitch follows, how deep the level
// dips), and the pitch follows a mean of the last 20 loops' revs. The second half goes on with the first one's line of the table.
void HOOK_ComputeRPMPitchShift__13AIEngineSound(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_loop.step.second_half()) return orig(c);
    constexpr u32 kMean = 244, kIndex = 256, kRevs = 260, kDeltas = 0x31be08;
    const u32 self = c.r[4].w[0], line = LW(self + kIndex) - 1;
    const float by = (line < 6 ? static_cast<float>(static_cast<s16>(LH(kDeltas + line * 2))) : 5000.0f) * 0.5f;
    const float target = read_float(self + kMean), was = read_float(self + kRevs);
    const float revs = was + by < target ? was + by : target < was - by ? was - by : target;
    write_float(self + kRevs, revs);
    c.f[0].f = revs * 0.0002f;
}

// On the grid they rev by a draw each loop, 4 in 100.
void HOOK_ComputeStartLineRPMPitchShift__13AIEngineSound(Ctx &c, void (*orig)(Ctx &))
{
    const u32 at = c.r[4].w[0] + 228;               // StartLineTargetPitch: 1 while it revs up
    const float target = read_float(at);
    orig(c);
    if (g_loop.step.second_half() && target != 1.0f && read_float(at) == 1.0f) write_float(at, target);
}
