// The game's own fixes, all that is not drawing (up to 0.18 in recomp/runtime/native.cpp): the race
// at 60 steps a second, the steering, the racers' and the traffic's thinking, a reset in a chase, the cloth and wheels between their
// places, and the memory a frame's calls of the game take from.
#include "game/game.h"
#include "game/alpha_editions.h"
#include "game/knock_over.h"

#include "stall.h"
#include "cores.h"
#include "memwatch.h"
#include "pcheap.h"
#include "game/old_file.h"
#include "lan.h"
#include "pcconfig.h"
#include "game/steps60.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

// The race's frame rate. eDisplayFrame holds a race to two vertical blanks a frame while the word at gp-25272 is set, and nothing else reads
// that word. Everything else goes by the time a frame took, from 1/60 s up (PrepareRealTimestep), so 0 there is a race at 60.
static void set_frame_rate(Ctx &c)
{
    static const u32 retail = LW(c.r[28].w[0] - 25272);
    SW(c.r[28].w[0] - 25272, pc_world_rate() > 30 ? 0 : retail);
}

// HP2_SPEEDTRACE=<m/s>: the frames around a car passing that speed. Car: Position +96, Velocity +112, wheels down +956, ForwardSpeed +960, gear +968, throttle +972, rpm +976
static void speed_trace(Ctx &c, u32 world, int n, float step, float wt)
{
    static const char *env = getenv("HP2_SPEEDTRACE");
    if (!env) return;
    static const float limit = (float)atof(env);
    struct Row { float wt, step, v, vx, vy, vz, z, thr, rpm; int wheels, gear; };
    enum { BEFORE = 45, AFTER = 45 };
    static Row ring[14][BEFORE];
    static u32 at[14];
    static int after[14], events;
    static float prev[14];
    const auto f = [](u32 a) { float x; memcpy(&x, host(a), 4); return x; };
    for (int i = 0; i < n; i++) {
        const u32 car = LW(world + 44 + i * 4);
        if (!car) continue;
        Row r{wt, step, f(car + 960), f(car + 112), f(car + 116), f(car + 120), f(car + 104), f(car + 972), f(car + 976), (int)LW(car + 956), (int)LW(car + 968)};
        const auto print = [&](const Row &x, char tag) {
            fprintf(stderr, "trace %d %c w %.3f dt %.4f v %.1f vel %.1f %.1f %.1f z %.1f thr %.2f rpm %.0f gear %d wheels %d\n", i, tag, x.wt, x.step, x.v, x.vx, x.vy, x.vz, x.z, x.thr, x.rpm, x.gear, x.wheels);
        };
        if (after[i] > 0) {
            print(r, '+');
            after[i]--;
        } else if (r.v > limit && prev[i] <= limit && events < 300) {
            events++;
            after[i] = AFTER;
            for (u32 k = 0; k < BEFORE; k++) print(ring[i][(at[i] + k) % BEFORE], '-');
            print(r, '*');
        }
        ring[i][at[i]++ % BEFORE] = r;
        prev[i] = r.v;
    }
}

// HP2_SPEEDLOG=1: every car once a second, for comparing frame rates: the distance it has gone, its top speed, its sharpest change of speed,
// and any speed that is not a number. World's table: count +28, cars +44; a car's ForwardSpeed +960 (tPursuit::GetSpeedMPHOrKPH)
bool stall_world(unsigned &clock_bits, unsigned &paused, unsigned &slow)
{
    if (!g_pc_ctx || !pc_racing() || pc_input_mode() != 2 || pc_race_menu() || pc_replay_playing()) return false;
    const u32 gp = g_pc_ctx->r[28].w[0], rm = LW(gp - 22440);
    clock_bits = LW(gp - 19572);            // WorldTimeSeconds
    paused = rm ? LW(rm + 16) : 0, slow = rm ? LW(rm + 20) : 0;
    return true;
}

static void speed_log(Ctx &c)
{
    static const bool on = getenv("HP2_SPEEDLOG") != nullptr;
    if (!on || !pc_racing()) return;
    const u32 gp = c.r[28].w[0], world = LW(gp - 22120);
    if (!world) return;
    const int n = (int)LW(world + 28);
    if (n <= 0 || n > 14) return;
    struct Track { u32 car; float last, dist, top, jolt; u32 bad; };
    static Track t[14];
    u32 ue = LW(gp - 19596);
    float step;
    memcpy(&step, &ue, 4);
    // paused, the step goes on but the world does not
    u32 uw = LW(gp - 19572);
    float wt;
    memcpy(&wt, &uw, 4);
    static float last_wt;
    const bool moved = wt != last_wt;
    last_wt = wt;
    if (moved) speed_trace(c, world, n, step, wt);
    // HP2_FORCEFINISH=<world seconds>: the player's car finishes there, second, as the game's debug menu does it (Race +1608 the place, +1612 the player)
    static const char *finish = getenv("HP2_FORCEFINISH");
    static bool finished;
    if (finish && !finished && wt > (float)atof(finish) && wt < (float)atof(finish) + 2 && LW(gp - 22272)) {   // not the last race's clock, before this one's starts
        finished = true;
        SW(LW(gp - 22272) + 1608, 2);
        SW(LW(gp - 22272) + 1612, 0);
        fprintf(stderr, "speedlog: forced finish at world %.2f\n", wt);
    }
    for (int i = 0; i < n; i++) {
        const u32 car = LW(world + 44 + i * 4);
        if (!car) continue;
        Track &k = t[i];
        if (k.car != car) k = {car, 0, 0, 0, 0, 0};
        float v;
        memcpy(&v, host(car + 960), 4);
        if (v != v || v > 1e6f || v < -1e6f) {
            k.bad++;
            continue;
        }
        const float a = v < 0 ? -v : v;
        if (moved) k.dist += a * step;
        if (a > k.top) k.top = a;
        if (step > 0) {
            const float d = (v - k.last) / step, j = d < 0 ? -d : d;
            if (j > k.jolt) k.jolt = j;
        }
        k.last = v;
    }
    static u32 last_real;
    const u32 real = LW(gp - 19608);
    if (real - last_real < 4000) return;        // RealTimer: 1/4000 s
    last_real = real;
    // ReplayManager (gp-22440): +0 it plays back, +16 paused, +20 slow motion (World::GetTimestep)
    const u32 rm = LW(gp - 22440);
    float boost[14] = {};
    int mover[14] = {};
    for (int i = 0; i < n; i++)
        if (const u32 car = LW(world + 44 + i * 4)) {
            memcpy(&boost[i], host(car + 992), 4);
            const u32 m = LW(car + 48), vt = m ? LW(m + 4) : 0;     // the mover: 1 the belt, 2 real physics, 3 mellow
            mover[i] = vt == 0x2bb090 ? 1 : vt == 0x2aeac8 ? 2 : vt == 0x2bc730 ? 3 : 0;
        }
    fprintf(stderr, "speedlog: fps %d replay %u paused %u slow %u real %.2f world %.2f step %.4f n %d", g_cfg.frame_rate, rm ? LW(rm) : 0, rm ? LW(rm + 16) : 0, rm ? LW(rm + 20) : 0,
            real / 4000.0, wt, step, n);
    for (int i = 0; i < n; i++) fprintf(stderr, " | %.0f %.1f %.1f %.0f %u %.2f %d", t[i].dist, t[i].last, t[i].top, t[i].jolt, t[i].bad, boost[i], mover[i]);
    fprintf(stderr, "\n");
    // the player's speed over the driving line's, the term of the catch-up (Player +160 its Average, +8 the value; +168 the peak)
    if (const u32 p = LW(gp - 20936)) {
        const u32 avg = LW(p + 160);
        float ratio = 0, peak = 0;
        if (avg) memcpy(&ratio, host(avg + 8), 4);
        memcpy(&peak, host(p + 168), 4);
        fprintf(stderr, "speedratio: world %.2f ratio %.3f peak %.3f\n", wt, ratio, peak);
    }
    // the race as the game counts it (Race: count +24, pRacingCars +1572; RacingCar: car +0, position +10, finished +12, lap +20)
    if (const u32 race = LW(gp - 22272)) {
        fprintf(stderr, "speedrace: world %.2f", wt);
        for (int i = 0; i < (int)LW(race + 24) && i < 8; i++) {
            const u32 rc = LW(race + 1572 + i * 4);
            if (!rc) continue;
            float lap;
            memcpy(&lap, host(rc + 20), 4);
            int index = -1;
            for (int k = 0; k < n; k++)
                if (LW(world + 44 + k * 4) == LW(rc)) index = k;
            fprintf(stderr, " | %d pos %d lap %.3f done %d", index, (int)(s8)LB(rc + 10), lap, (int)(s8)LB(rc + 12));
        }
        fprintf(stderr, "\n");
    }
}

// The racers think in turn: WorldLoopCounter % 8 is the place in the world's table of the one whose turn it is (AICarController::Think, ai-car-controller.md).
// So a racer thinks every 8 frames, every 0.27 s at the 30 frames the game was made for. A racer far from the players rides a BeltMover, which each think
// starts again from the car's speed and gains speed by it. At 60 frames there are twice the thinks. The turns go by the PS2's steps (steps60.h),
// whatever the frame rate. Think alone sees the counter so made; the collisions and the replay use the real one.
static void think_ticks(s64 &tick, s64 &prev) { tick = game::ps2_steps(), prev = game::ps2_steps_before(); }

// The player's steering at 60 frames. RealDriver::DoSteering moves the steering toward the stick by 9 a second times a factor that
// falls with the car's speed (1 down to 0.34), times the step, but never by less than 0.173 a step (the float at gp-31548, which
// nothing else reads). At the PS2's 30 steps a second that least step matters only above some 300 km/h; at 60 the steps are half as
// long and it is always the larger, so the steering turned in faster than made, by 15 % at low speed and 80 % at 250 km/h, the same
// at every speed. Here the least step is as long as the step is against a thirtieth of a second, which gives the same turn a second
// as at 30. Only at 60 frames and never for the attract demo (a PS2 recording); at 30 the function runs untouched.
// The zones: the game itself slows or stops the world's time for a moment (World::SetTimeScale, 0x14d620: the scale, for how long, and
// what to call then) when Player::RequestZone (0x177c88) grants one, asked by the player's buttons (Zone Freeze, Zone Zoom) or by the
// race (a spike belt, a warhead, the pursuit's logic, the player's own state). With the picture standing for half a second now and
// then in a race, the world standing while frames and sound go on, these are what the log is asked: each zone granted and each
// change of the time's scale, with the address it was asked from.
void HOOK_RequestZone__6Playeribbb(Ctx &c, void (*orig)(Ctx &))
{
    const u32 kind = c.r[5].w[0], f0 = c.r[6].w[0], f1 = c.r[7].w[0], f2 = c.r[8].w[0], from = c.r[31].w[0];
    if (lan_race()) { c.r[2].d[0] = 0; return; }            // none is granted there: the other players' time would not stand with this one's
    orig(c);
    static int told;
    if (c.r[2].w[0] && told < 400) told++, fprintf(stderr, "zone: kind %u granted (%u %u %u), asked from %08x\n", kind, f0, f1, f2, from);
}

void HOOK_SetTimeScale__5WorldffPFi_vi(Ctx &c, void (*orig)(Ctx &))
{
    static int told;
    if (told < 400) told++, fprintf(stderr, "zone: the world's time at %.2f for %.2f s, asked from %08x\n", c.f[12].f, c.f[13].f, c.r[31].w[0]);
    orig(c);
}

// The second thing that goes by the step and not by the time is the car's own steering scale (CarTypeInfo +768: 0.8 to 1.25, 1.0 for
// some; the cars' table is chunk 0x34600 of GLOBALB.BUN). DoSteering keeps the wheel's angle as a word (RealDriver +528) WITH the
// scale in it, and starts each step by reading it back as a part of the lock WITHOUT the scale. So every step pushes the steering
// out by the scale (above 1: toward the lock; below 1: back toward the middle) before it moves it toward the stick, and what a
// second of driving gives depends on how many steps it had. At 60 a car of scale 1.25 let go at speed returns to the middle up to
// twice as slowly and above some 260 km/h does not return at all (each step's push is as large as the step back); a car of 0.8
// never reaches its full lock. At 30 the same push comes half as often, and that is how the cars were tuned. So at 60 the word is
// handed to every second step with the scale taken out (the steps of the world's count that are odd, a count that replays keep):
// the push comes 30 times a second again. A step with the scale taken out and the half-size step toward the stick are together
// what one step of the PS2 is. HP2_NOSTEERSCALE=1: without this part.
// `part` is how much of a PS2's step this one is, 0.5 or 1, and not its length: in slowed time a step is shorter, the least step is not. Taken
// by the length (until 2026-12-26), it was a third of the PS2's there: the wheel went over 1.4 to 2.5 times slower, and cars of scale 1.2
// kept it turned at speed until the time went on as usual.
static void steer_step_60(Ctx &c, void (*orig)(Ctx &), float part, bool second, bool with_scale)
{
    const u32 gp = c.r[28].w[0], driver = c.r[4].w[0];
    const u32 at = gp - 31548, was = LW(at);
    float least;
    memcpy(&least, &was, 4);
    const float scaled = least * part;
    if (scaled < least) {
        u32 w;
        memcpy(&w, &scaled, 4);
        SW(at, w);
    }
    static bool told;
    if (!told && scaled < least) {
        told = true;
        fprintf(stderr, "steering: 60 frames, the least step %.4f for a step of %.5f s (%.4f at 30 frames)\n", scaled, c.f[12].f, least);
    }
    if (second && with_scale) {
        const u32 car = LW(driver + 560), info = car ? LW(car + 12) : 0;
        if (info) {
            const u32 bits = LW(info + 768);
            float scale;
            memcpy(&scale, &bits, 4);
            if (scale > 0.1f && scale < 10.0f && scale != 1.0f) {
                const int word = (s16)LH(driver + 528);
                SH(driver + 528, (u16)(s16)((float)word / scale));
                static bool told_scale;
                if (!told_scale) {
                    told_scale = true;
                    fprintf(stderr, "steering: 60 frames, the car's steering scale %.2f is fed back on every second step only\n", scale);
                }
            }
        }
    }
    orig(c);
    SW(at, was);
}

// HP2_STEERTEST=1: at the first step of a player's steering, the game's own function run over manoeuvres of two seconds for every
// steering scale the table of cars has (CarTypeInfo, 64 of 1376 bytes at gp-20616), at 36 to 360 km/h, going straight and sliding
// 20 degrees either way (the countersteering's branch): at 30 steps, at 60 with the least step alone (as it was), and at 60 with the
// scale's part too. For each scale the log gets how far the wheel at 60 was from the wheel at 30 (the worst and the mean of all
// thirtieths of a second, in parts of the lock) and in how many runs the wheel let go did not come back. HP2_STEERTEST=2: each run's
// line as well. Everything touched is put back.
static float steer_move(int move, float t)
{
    switch (move) {
    case 0: return t < 1.0f ? 1.0f : 0.0f;                              // full lock for a second, let go
    case 1: return t < 0.6f ? 1.0f : t < 1.2f ? -1.0f : 0.0f;           // one way, the other, let go
    case 2: return t < 1.4f && (int)(t / 0.2f) % 2 == 0 ? -1.0f : 0.0f; // taps of a fifth of a second, the other way
    case 3: return t < 1.0f ? 0.5f : 0.0f;                              // half a stick
    default: return t < 1.0f ? t : t < 1.5f ? 1.0f - (t - 1.0f) * 2.0f : 0.0f;     // a stick pushed slowly over and back
    }
}

static void steer_selftest(Ctx &c, void (*orig)(Ctx &))
{
    static const bool lines = atoi(getenv("HP2_STEERTEST")) >= 2;
    const Ctx saved = c;
    const u32 gp = c.r[28].w[0], driver = c.r[4].w[0], car = LW(driver + 560), info = car ? LW(car + 12) : 0, table = LW(gp - 20616);
    if (!info || !table) return;
    const u16 word0 = LH(driver + 528);
    const u32 counter0 = LW(driver + 584), stick0 = LW(driver + 596), speed0 = LW(car + 960), scale0 = LW(info + 768), weight0 = LW(gp - 22528);
    u8 velocity0[16];
    memcpy(velocity0, host(car + 112), 16);
    auto put = [](u32 a, float f) {
        u32 w;
        memcpy(&w, &f, 4);
        SW(a, w);
    };
    auto get = [](u32 a) {
        const u32 w = LW(a);
        float f;
        memcpy(&f, &w, 4);
        return f;
    };
    // the scales the cars have
    std::vector<float> scales;
    for (int i = 0; i < 64; i++) {
        const float sc = get(table + (u32)i * 1376 + 768);
        if (sc > 0.1f && sc < 10.0f && std::find(scales.begin(), scales.end(), sc) == scales.end()) scales.push_back(sc);
    }
    std::sort(scales.begin(), scales.end());
    // a velocity that is a slide of some 20 degrees either way: found by asking the game's own CarState::GetYawAlways (0x1c08d0)
    float slide[3][2] = {{0, 0}, {0, 0}, {0, 0}};
    float found[3] = {0, 0, 0};
    put(car + 960, 50.0f);
    for (int deg = 0; deg < 360; deg++) {
        const float vx = cosf(deg * 0.0174533f), vy = sinf(deg * 0.0174533f);
        put(car + 112, vx * 50.0f), put(car + 116, vy * 50.0f), put(car + 120, 0.0f), put(car + 124, 0.0f);
        c = saved;
        c.r[4].d[0] = car + 64;
        ps2_call(c, 0x1c08d0);
        const float yaw = c.f[0].f * 57.29578f;
        for (int k = 1; k < 3; k++) {
            const float want = k == 1 ? 20.0f : -20.0f;
            if (found[k] == 0 || fabsf(yaw - want) < fabsf(found[k] - want)) found[k] = yaw, slide[k][0] = vx, slide[k][1] = vy;
        }
    }
    fprintf(stderr, "steertest: %d scales in the table; the slides found are %.1f and %.1f degrees\n", (int)scales.size(), found[1], found[2]);
    struct Sum {
        double worst[2] = {0, 0}, mean[2] = {0, 0};
        int n = 0, stuck[3] = {0, 0, 0}, runs = 0;
        float worst_speed[2] = {0, 0};
        int worst_move[2] = {0, 0}, worst_slide[2] = {0, 0};
    };
    for (float scale : scales) {
        Sum sum;
        for (int k = 0; k < 3; k++)
            for (int sp = 10; sp <= 100; sp += 10)
                for (int move = 0; move < 5; move++) {
                    float series[3][60];
                    for (int mode = 0; mode < 3; mode++) {      // 30; 60 with the least step; 60 with the scale's part too
                        const int fps = mode ? 60 : 30;
                        SH(driver + 528, 0);
                        SW(driver + 584, 0);
                        put(car + 112, slide[k][0] * sp), put(car + 116, slide[k][1] * sp), put(car + 120, 0.0f), put(car + 124, 0.0f);
                        put(car + 960, (float)sp);
                        put(info + 768, scale);
                        for (int step = 0; step < fps * 2; step++) {
                            put(driver + 596, steer_move(move, (step + 0.001f) / fps));
                            c = saved;
                            c.f[12].f = 1.0f / fps;
                            if (mode == 0) orig(c);
                            else steer_step_60(c, orig, 0.5f, (step & 1) != 0, mode == 2);
                            if (fps == 30 || (step & 1)) series[mode][fps == 30 ? step : step / 2] = (s16)LH(driver + 528) * (360.0f / 65536.0f);
                        }
                    }
                    float lock = 0.01f;
                    for (float v : series[0]) lock = std::max(lock, fabsf(v));
                    sum.runs++;
                    for (int mode = 0; mode < 3; mode++)
                        if (fabsf(series[mode][59]) > 0.1f * lock) sum.stuck[mode]++;
                    for (int m = 0; m < 2; m++) {
                        double w = 0;
                        for (int i = 0; i < 60; i++) {
                            const double diff = fabs(series[m + 1][i] - series[0][i]) / lock;
                            w = std::max(w, diff);
                            sum.mean[m] += diff;
                        }
                        if (w > sum.worst[m]) sum.worst[m] = w, sum.worst_speed[m] = (float)sp, sum.worst_move[m] = move, sum.worst_slide[m] = k;
                    }
                    sum.n += 60;
                    if (lines) {
                        fprintf(stderr, "steertest: run scale %.2f slide %d speed %d move %d lock %.2f |", scale, k, sp, move, lock);
                        for (int mode = 0; mode < 3; mode++) {
                            fprintf(stderr, " [%s]", mode == 0 ? "30" : mode == 1 ? "60" : "60fix");
                            for (int i = 0; i < 60; i += 1) fprintf(stderr, " %.2f", series[mode][i]);
                        }
                        fprintf(stderr, "\n");
                    }
                }
        fprintf(stderr,
                "steertest: scale %.2f, %d runs | 60 as it was: worst %.0f%% of the lock (at %.0f km/h, move %d, slide %d), mean %.1f%%, not back in %d | "
                "60 with the scale's part: worst %.0f%% (at %.0f km/h, move %d, slide %d), mean %.1f%%, not back in %d | at 30 not back in %d\n",
                scale, sum.runs, sum.worst[0] * 100, sum.worst_speed[0] * 3.6f, sum.worst_move[0], sum.worst_slide[0], sum.mean[0] / sum.n * 100, sum.stuck[1],
                sum.worst[1] * 100, sum.worst_speed[1] * 3.6f, sum.worst_move[1], sum.worst_slide[1], sum.mean[1] / sum.n * 100, sum.stuck[2], sum.stuck[0]);
    }
    SH(driver + 528, word0);
    SW(driver + 584, counter0);
    SW(driver + 596, stick0);
    SW(car + 960, speed0);
    SW(info + 768, scale0);
    SW(gp - 22528, weight0);
    memcpy(host(car + 112), velocity0, 16);
    c = saved;
}

// TEMP HP2_FORCECAR=<type>: every car of a race is that type (a number of the cars' table: 4 the Crown Victoria, 13 the TS50, 47 the
// Murcielago), with its first skin. For driving one car at 30 and at 60 frames by the same hands (HP2_TURNTEST).
void HOOK_BuildRideInfo__18FrontendPlayerInfoP8RideInfo7CarTypeUii(Ctx &c, void (*orig)(Ctx &))
{
    static const char *force = getenv("HP2_FORCECAR");
    if (force) c.r[6].d[0] = (u32)atoi(force);
    if (game::build_edition_ride(c.r[5].w[0], c.r[6].w[0], c.r[7].w[0])) return;        // (alpha_editions.cpp)
    orig(c);
}

// TEMP HP2_TRAFFICLOG=1 (the user, 2026-11-14: "traffic is sometimes off its lane toward the shoulder; is that a bug?"). After a
// traffic driver's Think: its action (AIAction::Type: 1 avoid cars, 5 just drive, 6 pull over, 7 get unstuck, 9 just got hit, 10
// accident recovery), its place across the route point it is at (to the right of the point's direction, metres: TrackRoutePoint::
// GetPosition's own sign) beside where its driving line is there (DrivingLineOffsets[line] / 256, DrivingLocation::GetLinePosition),
// and the road's two widths. TrafficDriver: +0 the Car, +504 its DrivingLocation (route, point, line), +532 its AIAction (+588 type).
// ---- the AI drivers' averages at more than 30 steps a second (2026-11-14; on at the user's word after the measurements) ----
// Average (0x18fbf0) is a ring of N samples: +0 N, +1 the next slot, +2 how many are in, +4 their sum, +8 their mean, +12 the
// floats. PidError (two of them: +0 the integral's, +16 the derivative's; +32 the value now, +36 before) records once a call
// (PidError::Record, 0x18ff30: the integral's ring gets step x the mean of the two values, the derivative's the change over the
// step), and PsychoDriver::Drive calls it every frame for the heading, the velocity's heading (15 and 5 samples each) and the speed
// (6 and 3). So a window is N frames: half a second and a sixth at the PS2's 30, half of that at 60, and the integral's share of
// the steering (its sum times a gain) is half what it was for the same error.
// The rings PsychoDriver's constructor makes get room for eight times their N here, with N kept in the pad byte (+3). A ring is
// N long times the world's steps a second over 30 (pc_world_rate: 2 N at 60 and at 120, the same time as N at 30); for the
// attract demo, a PS2's recording, N. A ring found at another length is made over from its newest samples. The length is in the
// game's snapshots of an Average (its DoSnapshot saves +0 and that many floats), so a replay keeps it. HP2_PIDFRAMES=1: N always,
// as the game has it. Measured: racers in the soft physics kept their line at 60 with a median 1.4 to 1.9 m off it
// against 0.7 to 1.1 at 30; with this 0.9 to 1.1.
void HOOK___7Averagei(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], n = c.r[5].w[0], ra = c.r[31].w[0];
    if (((ra < 0x139760 || ra >= 0x1398c8) && ra != 0x20412c && ra != 0x23a450) || n < 1 || n > 31) return orig(c);       // not PsychoDriver's, BeltMover's, RealController's
    c.r[5].d[0] = n * 8;
    orig(c);
    SB(self, (u8)n);
    SB(self + 3, (u8)n);
}

static void average_resize(u32 a, u32 want)
{
    const u32 slots = LB(a), cur = LB(a + 1), n = LB(a + 2), data = LW(a + 12), room = LB(a + 3) * 8u;
    if (!slots || !data || want > room) return;
    float old[256], kept[256];
    memcpy(old, host(data), slots * 4);
    u32 k = 0;
    const u32 take = n < want ? n : want;
    for (u32 i = 0; i < take; i++) {            // the newest `take`, oldest first: the newest is the slot before `cur`
        const u32 back = take - 1 - i;
        kept[k++] = old[(cur + slots * 2 - 1 - back) % slots];
    }
    float total = 0;
    for (u32 i = 0; i < k; i++) total += kept[i];
    memset(host(data), 0, room * 4);
    memcpy(host(data), kept, k * 4);
    const float mean = k ? total / (float)k : 0.0f;
    SB(a, (u8)want);
    SB(a + 1, (u8)(k % want));
    SB(a + 2, (u8)k);
    memcpy(host(a + 4), &total, 4);
    memcpy(host(a + 8), &mean, 4);
}

void average_by_time(Ctx &c, u32 a)              // steps60.cpp calls it for the player's
{
    static const bool by_frames = getenv("HP2_PIDFRAMES") != nullptr;
    const u32 rc = LW(c.r[28].w[0] - 22216), base = LB(a + 3);
    const u32 times = by_frames || (rc && LW(rc) == 9) ? 1u : (u32)std::min(std::max(pc_world_rate() / 30, 1), 8);
    if (base && LB(a) != base * times) average_resize(a, base * times);
}

void HOOK_Record__8PidErrorff(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0];
    for (u32 a : {self, self + 16}) average_by_time(c, a);
    orig(c);
}

// A racer far from the players leans and slides by the mean of the last 30 steps' sideways pull of its line (BeltMover +48): a second
// at the PS2's 30, half of that at 60. The same ring, by the same means (2026-12-24).
void HOOK_Move__9BeltMoverf(Ctx &c, void (*orig)(Ctx &))
{
    void steps60_belt(Ctx &c, void (*orig)(Ctx &));             // steps60.cpp: its speed is the whole step's
    if (const u32 mean = LW(c.r[4].w[0] + 48)) average_by_time(c, mean);
    steps60_belt(c, orig);
}

// TEMP HP2_TRAFFICLOG / HP2_AILOG: a thinker's car across its driving line (see HOOK_Think__13TrafficDriverf), every sixth frame
static void ai_line_log(Ctx &c, u32 driver, const char *who)
{
    if (g_frame_no % 6) return;
    const u32 car = LW(driver), loc = LW(driver + 504), action = LW(driver + 532);
    const u32 route = loc ? LW(loc) : 0, point = loc ? LW(loc + 4) : 0, line = loc ? LW(loc + 8) : 0;
    if (!car || !route || !point || line > 20) return;
    float pos[3], p[2], d[2], widths[2], v[3];
    memcpy(pos, host(car + 80), 12);
    memcpy(p, host(point), 8);
    memcpy(d, host(point + 12), 8);
    memcpy(widths, host(point + 24), 8);
    memcpy(v, host(car + 96), 12);
    const float across = (pos[0] - p[0]) * d[1] - (pos[1] - p[1]) * d[0], along = (pos[0] - p[0]) * d[0] + (pos[1] - p[1]) * d[1];
    const float authored = (float)(s16)LH(point + 48 + 2 * line) / 256.0f;
    fprintf(g_hle_log, "%s: frame %u t %.2f car %08x mode %u action %d%s route %d line %u across %.2f line's %.2f off %.2f widths %.1f %.1f along %.1f at %.1f %.1f%c", who, g_frame_no,
            (double)LW(c.r[28].w[0] - 19576) / 4000.0, car, LW(car + 36), action ? (int)LW(action + 588) : -1,
            action && LW(action + 588) == 6 ? (LW(action + 620) ? " to the edge" : " holding") : "", (int)(s16)LH(route + 10), line, across, authored, across - authored, widths[0],
            widths[1], along, pos[0], pos[1], 10);
}

void HOOK_Think__13TrafficDriverf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 driver = c.r[4].w[0];
    // The traffic's turn to think at 60 frames (2026-11-14, the user's word after the measurements). A traffic
    // car (DriverInfo's class 3: car +20, class +8) thinks when WorldLoopCounter % 12 is odd and half of it is the car's place
    // among the traffic (the cars of World's table from +40 to +28, table at +44): once in 12 loops of the world, 0.4 s on the
    // PS2. At 60 frames the loops come twice as fast, the plan of points is made anew every 0.2 s, and the traffic keeps its line
    // worse: twice the time more than a metre off it (measured). So at 60 the turn goes by the PS2's steps, as the racers' does:
    // the count the function sees is the car's own phase on the loop where its step begins, and
    // nobody's otherwise. The attract demo is a PS2's recording and thinks as it was made. HP2_TRAFFICFRAMES=1: by loops, as before.
    {
        const u32 gp = c.r[28].w[0], rc = LW(gp - 22216), car = LW(driver), info = car ? LW(car + 20) : 0;
        static const bool by_frames = getenv("HP2_TRAFFICFRAMES") != nullptr;
        int me = -1;
        if (pc_world_rate() > 30 && !(rc && LW(rc) == 9) && !by_frames && info && LW(info + 8) == 3) {
            const u32 world = LW(gp - 22120);
            const int from = (int)LW(world + 40), count = (int)LW(world + 28) - from;
            for (int i = 0; i < count && i < 6; i++)
                if (LW(world + 44 + (u32)(from + i) * 4) == car) me = i;
        }
        if (me < 0) {
            orig(c);
        } else {
            const s32 real = (s32)LW(gp - 19552);
            s64 tick, prev;
            think_ticks(tick, prev);
            const int mine = me * 2 + 1;
            bool turn = false;
            if (tick < prev) turn = tick % 12 == mine;          // the clock went back: another race
            else if (tick - prev >= 12) turn = true;
            else
                for (s64 t = prev + 1; t <= tick; t++)
                    if (t % 12 == mine) turn = true;
            const int want = turn ? mine : 0;                   // an even phase is nobody's
            s32 fake = real - (((real % 12) - want + 12) % 12);
            if (fake < 0) fake += 12;
            SW(gp - 19552, (u32)fake);
            orig(c);
            SW(gp - 19552, (u32)real);
        }
    }
    static const bool on = getenv("HP2_TRAFFICLOG") != nullptr;
    if (on) ai_line_log(c, driver, "traffic");
}

// TEMP HP2_FORCETRACK=<n>: the quick race's track is that one, for the same road in two runs; the log says what was picked.
void HOOK_PickTrackNumberForExpressGame__Fv(Ctx &c, void (*orig)(Ctx &))
{
    static const char *force = getenv("HP2_FORCETRACK");
    orig(c);
    const u32 desc = c.r[2].w[0];
    fprintf(stderr, "quick race: track %d (and %d) picked%s\n", (int)LW(desc + 8), (int)LW(desc + 12), force ? ", another is forced" : "");
    if (force) {
        SW(desc + 8, (u32)atoi(force));
        if (const char *second = strchr(force, ',')) SW(desc + 12, (u32)atoi(second + 1));
    }
    lan_pick_track(desc);
}

// TEMP HP2_TURNTEST=<m/s>: the port's own hands in a live race, by the world's clock and the car's speed, so that the same drive can
// be had at 30 and at 60 frames: full throttle from the moment the car is the player's; at that speed full left with the throttle
// kept, for 1.5 s; then nothing. native_turntest_pad gives the buttons (1 throttle, 2 left); the steering's hook writes the car's
// state after each of its steps while the test runs.
static int g_turn_phase;                // 0 before the speed, 1 turning, 2 done
static float g_turn_from;               // the world's time the turn began at

static float turn_fl(u32 a)
{
    const u32 w = LW(a);
    float f;
    memcpy(&f, &w, 4);
    return f;
}

int native_turntest_pad()
{
    static const char *want = getenv("HP2_TURNTEST");
    if (!want || !g_pc_ctx || !pc_car_input()) return 0;
    const u32 gp = g_pc_ctx->r[28].w[0], world = LW(gp - 22120), car = world ? LW(world + 44) : 0;
    if (!car) return 0;
    const float speed = turn_fl(car + 960), now = turn_fl(gp - 19572);
    if (g_turn_phase == 0 && speed >= (float)atof(want)) g_turn_phase = 1, g_turn_from = now;
    const char *hold = strchr(want, ',');           // HP2_TURNTEST=<m/s>,<seconds of the turn>
    if (g_turn_phase == 1 && now - g_turn_from >= (hold ? (float)atof(hold + 1) : 1.5f)) g_turn_phase = 2;
    return g_turn_phase == 0 ? 1 : g_turn_phase == 1 ? 3 : 0;
}

static void turntest_log(Ctx &c)
{
    static const bool on = getenv("HP2_TURNTEST") != nullptr;
    static int after;
    if (!on || !pc_car_input()) return;
    if (g_turn_phase == 2 && ++after > 60) return;
    const u32 gp = c.r[28].w[0], driver = c.r[4].w[0], car = LW(driver + 560);
    static bool named;
    if (!named) {
        named = true;
        const u32 info = LW(car + 12);
        fprintf(stderr, "turntest: the car is %s, steering scale %.2f, kind %u\n", (const char *)host(info), turn_fl(info + 768), LW(info + 1336));
    }
    Ctx yaw = c;
    yaw.r[4].d[0] = car + 64;
    ps2_call(yaw, 0x1c08d0);            // CarState::GetYawAlways: the slide's angle
    fprintf(stderr, "turntest: t %.4f phase %d since %.4f speed %.3f pos %.3f %.3f %.3f vel %.3f %.3f %.3f slip %.3f word %d stick %.2f step %.5f\n",
            turn_fl(gp - 19572), g_turn_phase, g_turn_phase ? turn_fl(gp - 19572) - g_turn_from : 0.0f, turn_fl(car + 960), turn_fl(car + 96), turn_fl(car + 100),
            turn_fl(car + 104), turn_fl(car + 112), turn_fl(car + 116), turn_fl(car + 120), yaw.f[0].f * 57.29578f, (int)(s16)LH(driver + 528), turn_fl(driver + 596),
            c.f[12].f);
}

static void steering_hook(Ctx &c, void (*orig)(Ctx &));

void HOOK_DoSteering__10RealDriverf12JoystickPort(Ctx &c, void (*orig)(Ctx &))
{
    const Ctx before = c;
    steering_hook(c, orig);
    Ctx at = before;
    turntest_log(at);
}

static void steering_hook(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], rc = LW(gp - 22216);
    static const bool off = getenv("HP2_NOSTEERFIX") != nullptr, scale_off = getenv("HP2_NOSTEERSCALE") != nullptr;
    static const bool test = getenv("HP2_STEERTEST") != nullptr;
    static bool tested;
    if (test && !tested) {
        tested = true;
        steer_selftest(c, orig);
    }
    if (off || pc_world_rate() == 30 || (rc && LW(rc) == 9)) {
        orig(c);
        return;
    }
    if (test) {
        static int said;
        if (said < 16) said++, fprintf(stderr, "steertest: a real step, the world's count %u, the step %.5f s, driver %08x\n", LW(gp - 19552), c.f[12].f, c.r[4].w[0]);
    }
    // Which steps get the car's scale fed back as the game does it: the one that begins each of the PS2's (steps60.h, a count that
    // replays keep); every other step has it taken out. When a step is long it is still 30 times a second. HP2_STEERPARITY=1: by the
    // count's last bit, as before 2026-11-14.
    static const bool parity = getenv("HP2_STEERPARITY") != nullptr;
    s64 tick, prev;
    think_ticks(tick, prev);
    steer_step_60(c, orig, game::world_step().part, parity ? (LW(gp - 19552) & 1) != 0 : tick == prev, !scale_off);
}

// The driver's animation at 60 frames. AnimatedDriver::BuildQuaternionTable (0x1aa2f0, from the car's drawing) takes the pose in whole
// frames of the animations: the hands by the frame that CalculateSteeringFrameNumber makes of the steering (15 to 45, cut to a whole
// number), and each playing clip (a gear change, a hit, a look back) by AnimationPlayer::GetFrameNumber, one frame for two sixtieths of
// the world's clock. The animation's own functions take a frame as a float and cut it too. So at 60 frames a second a clip stood still
// every other frame and the hands moved in steps. Here, at 60 only, the part of a frame that those two cut off is kept, and the three
// functions that read the animation give the pose between the frame and the next by it: each bone's rotation turned the short way and
// made of length one again, the root's place in a straight line. Nothing but the picture reads the pose. At 30 nothing is touched;
// HP2_NODRIVER60=1: as the game does it.
static bool g_drv_on;           // inside BuildQuaternionTable, at 60 frames
static float g_drv_part;        // how far past its whole frame the pose that is taken next is: 0 to 1
static bool g_drv_told;

void HOOK_BuildQuaternionTable__14AnimatedDriverP10eAnimationP11bQuaternionP8bVector3(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NODRIVER60") != nullptr;
    g_drv_on = !off && pc_world_rate() > 30;
    g_drv_part = 0;
    {
        const game::PeriodicChecks checks(c, game::world_step().opens);      // a driver with nothing to do moves every 120th loop
        orig(c);
    }
    g_drv_on = false;
    g_drv_part = 0;
}

void HOOK_CalculateSteeringFrameNumber__14AnimatedDriver(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0];
    orig(c);
    if (!g_drv_on) return;
    const u32 w = LW(LW(self + 28));        // the steering's frame as it is kept, before it is cut
    float kept;
    memcpy(&kept, &w, 4);
    const float part = kept - (float)(s32)c.r[2].w[0];
    g_drv_part = part > 0.0f && part < 1.0f ? part : 0.0f;
}

void HOOK_GetFrameNumber__15AnimationPlayer(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    orig(c);
    if (!g_drv_on) return;
    const s32 past = (s32)(LW(gp - 19568) - LW(self + 4)), pause = (s32)LW(self + 12), frame = (s32)c.r[2].w[0];
    // Up to where it goes: over and over (-1), to the frame it waits at, or (0: a gear change, a hit, the gestures) to its own last one,
    // past which the next clip's frames begin.
    const u32 info = LW(self);
    const s32 last = pause ? pause : (s32)(LW(info + 12) + LW(info + 16)) - 1;
    g_drv_part = past > 0 && (past & 1) && (last == -1 || frame < last) ? 0.5f : 0.0f;
    if (g_drv_part > 0 && !g_drv_told) {
        g_drv_told = true;
        fprintf(stderr, "driver: a clip between its frames %d and %d (60 frames)\n", frame, frame + 1);
    }
}

// q = a turned toward b by t, the short way, of length one
static void drv_blend(float *q, const float *a, const float *b, float t)
{
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], s = dot < 0.0f ? -1.0f : 1.0f;
    float n = 0.0f;
    for (int k = 0; k < 4; k++) q[k] = a[k] + (b[k] * s - a[k]) * t, n += q[k] * q[k];
    if (n > 1e-12f) {
        n = 1.0f / sqrtf(n);
        for (int k = 0; k < 4; k++) q[k] *= n;
    } else memcpy(q, a, 16);
}

// The scenes of a ticket and an arrest (NisManager) at 60 frames, the same way. NisManager::Render (0x1b2c90) has SetupForRendering (0x1b13f0) give
// the scene's characters their frame, GetFrameNumber (0x1b2c70): one for two ticks of the clock at gp-19564 since the scene began,
// kept as a float in each eAnimation (+48) and cut to a whole number by the functions below. On an odd tick the frame kept is made
// half a frame more here (unless it is the animation's last), and while the scene is drawn those functions give the pose between.
// Where the scene cuts, a character is put elsewhere from one frame to the next (COP_TICKET03 after its frame 51, 0.44 m; no step of the
// others is over 0.23): there is nothing between those two.
static bool g_nis_on;           // inside NisManager::Render, at 60 frames
static bool g_nis_told;

void HOOK_Render__10NisManagerP5eView(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NODRIVER60") != nullptr;
    g_nis_on = !off && pc_world_rate() > 30;
    orig(c);
    g_nis_on = false;
}

static core::Vec3 nis_root(Ctx &c, u32 solid, int frame)       // eAnimationSolid::GetTranslation at a whole frame
{
    const Ctx saved = c;
    const u32 out = c.r[29].w[0] - 0x100;
    c.r[4].d[0] = solid, c.r[5].d[0] = out, c.f[12].f = (float)frame;
    c.r[29].d[0] -= 0x200;
    ps2_call(c, 0x1a78e0);
    c = saved;
    return game::read_vec3(out);
}

void HOOK_SetupForRendering__10NisManager(Ctx &c, void (*orig)(Ctx &))
{
    constexpr float kCut = 0.33f;       // metres in a frame
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    orig(c);
    if (!g_nis_on) return;
    const s32 past = (s32)(LW(gp - 19564) - LW(self + 72));
    if (past <= 0 || !(past & 1)) return;
    for (u32 at : {self + 128, self + 176}) {
        const u32 anim = LW(at), solid = anim ? LW(anim + 40) : 0;
        if (!solid) continue;
        const u32 w = LW(anim + 48);
        float frame;
        memcpy(&frame, &w, 4);
        if (frame < 0.0f || (int)frame + 1 >= (int)LH(solid + 68)) continue;
        if (core::length(nis_root(c, solid, (int)frame + 1) - nis_root(c, solid, (int)frame)) > kCut) continue;
        frame = (float)(int)frame + 0.5f;
        u32 nw;
        memcpy(&nw, &frame, 4);
        SW(anim + 48, nw);
        if (!g_nis_told) {
            g_nis_told = true;
            fprintf(stderr, "driver: a scene's character between its frames %d and %d (60 frames)\n", (int)frame, (int)frame + 1);
        }
    }
}

// The camera of such a scene has a key for two ticks of the clock as well (MaxCameraMover::Update: Keys[(WorldTime - StartTime) / 2]): at 60
// it stood every other step while the people moved. On an odd tick the key it takes is the one between two for the call. Not over a cut:
// the cameras of Ticket03 go 6 m and turn round from key 51 to 52, all others less than a third of a metre and a few degrees a key.
void HOOK_Update__14MaxCameraMover(Ctx &c, void (*orig)(Ctx &))
{
    struct Key {
        float at[4], turn[4];
        s32 lens, pad[3];
    };
    static_assert(sizeof(Key) == 48);
    static const bool off = getenv("HP2_NODRIVER60") != nullptr;
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    const s32 past = (s32)(LW(gp - 19568) - LW(self + 52)), key = past / 2;
    if (off || pc_world_rate() <= 30 || past <= 0 || !(past & 1) || key + 1 >= (s32)LW(self + 64)) return orig(c);
    const u32 at = LW(self + 56) + (u32)key * sizeof(Key);
    Key a, b;
    memcpy(&a, host(at), sizeof a), memcpy(&b, host(at + sizeof(Key)), sizeof b);
    const float gone = std::hypot(b.at[0] - a.at[0], b.at[1] - a.at[1], b.at[2] - a.at[2]);
    const float same = std::fabs(a.turn[0] * b.turn[0] + a.turn[1] * b.turn[1] + a.turn[2] * b.turn[2] + a.turn[3] * b.turn[3]);
    if (gone > 2.0f || same < 0.966f) return orig(c);            // (half a turn's cosine: 30 degrees)
    Key between = a;
    for (int k = 0; k < 3; k++) between.at[k] = (a.at[k] + b.at[k]) * 0.5f;
    drv_blend(between.turn, a.turn, b.turn, 0.5f);
    between.lens = (a.lens + b.lens) / 2;
    memcpy(host(at), &between, sizeof between);
    orig(c);
    memcpy(host(at), &a, sizeof a);
}

// The frame after the one asked for is in the animation: there is something to go toward, and how far. For the driver the part is
// the one kept (g_drv_part); in a scene it is what the frame itself has past its whole number.
static bool drv_between(u32 solid, float frame, int &whole, float &part)
{
    whole = (int)frame;
    part = g_drv_on ? g_drv_part : g_nis_on ? frame - (float)whole : 0.0f;
    return part > 0.0f && part < 1.0f && whole >= 0 && whole + 1 < (int)LH(solid + 68);
}

void HOOK_GetRotation__15eAnimationSolidP11bQuaternionif(Ctx &c, void (*orig)(Ctx &))
{
    const u32 solid = c.r[4].w[0], out = c.r[5].w[0], bone = c.r[6].w[0];
    int whole;
    float part;
    if (!drv_between(solid, c.f[12].f, whole, part)) return orig(c);
    float a[4], b[4], q[4];
    orig(c);
    memcpy(a, host(out), 16);
    c.r[4].d[0] = solid, c.r[5].d[0] = out, c.r[6].d[0] = bone, c.f[12].f = (float)(whole + 1);
    orig(c);
    memcpy(b, host(out), 16);
    drv_blend(q, a, b, part);
    memcpy(host(out), q, 16);
}

void HOOK_GetRotations__15eAnimationSolidP11bQuaternionf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 solid = c.r[4].w[0], out = c.r[5].w[0], bones = LH(solid + 70);
    int whole;
    float part;
    static float a[256][4];
    if (!drv_between(solid, c.f[12].f, whole, part) || bones > 256) return orig(c);
    orig(c);
    memcpy(a, host(out), bones * 16);
    c.r[4].d[0] = solid, c.r[5].d[0] = out, c.f[12].f = (float)(whole + 1);
    orig(c);
    float *b = (float *)host(out);
    for (u32 i = 0; i < bones; i++) {
        float q[4], next[4];
        memcpy(next, b + i * 4, 16);
        drv_blend(q, a[i], next, part);
        memcpy(b + i * 4, q, 16);
    }
}

void HOOK_GetTranslation__15eAnimationSolidP8bVector3f(Ctx &c, void (*orig)(Ctx &))
{
    const u32 solid = c.r[4].w[0], out = c.r[5].w[0];
    int whole;
    float part;
    if (!drv_between(solid, c.f[12].f, whole, part)) return orig(c);
    float a[3], b[3];
    orig(c);
    memcpy(a, host(out), 12);
    c.r[4].d[0] = solid, c.r[5].d[0] = out, c.f[12].f = (float)(whole + 1);
    orig(c);
    memcpy(b, host(out), 12);
    for (int k = 0; k < 3; k++) a[k] += (b[k] - a[k]) * part;
    memcpy(host(out), a, 12);
}

// The track's moving things at 60 frames (issue 91, 2026-12-21): Coastal's water wheel (WATERWHEEL, 120 places in 4 s) and its turning
// belt (W_TURNINGBELT_01), the propellers on location 2 (XA_PROP_A_01/02), the bushes a car hits (BUSHSHAKE_A/B, INGAMEB.BUN, once
// through). Each is a rigid animation (chunk 0x34012), a matrix for every place, all of them FrameRateScale 2: a place for two
// sixtieths of the world's clock. eRigidAnimation::GetMatrixAtTime (0x1a7518) takes Matricies[time / FrameRateScale % NumFrames] and
// nothing between, so at 60 frames a second a wheel stood still every other frame and the pictures between frames could not help it
// (a step it moved, a step it stood). Here, at 60 only, a time between two places gives the matrix between them: each of the three
// axes in a straight line made of the length the two have between them (a turn about one axis stays a turn), the place in a straight
// line. A looping one goes from its last place to its first; one that plays once (TriggerableFlag) stays at its last. Two places more
// than 60 degrees apart are taken as a jump and left as the game has them. Its one caller is eModel::SetupRigidAnimation, from the
// drawing (eModel::Render and the native scenery's copy of its start): nothing but the picture reads it. At 30 nothing is touched;
// HP2_NORIGID60=1: as the game does it; Options > Advanced > Track Animations at Default too (hp2.ini track_animations=0).
void HOOK_GetMatrixAtTime__15eRigidAnimationP8bMatrix4i(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off_env = getenv("HP2_NORIGID60") != nullptr;
    const bool off = off_env || !g_cfg.track_anim;
    static bool told;
    const u32 anim = c.r[4].w[0], out = c.r[5].w[0];
    const s32 time = (s32)c.r[6].w[0], frames = (s32)(s16)LH(anim), scale = (s32)(s8)LB(anim + 3);
    const bool once = (s8)LB(anim + 2) != 0;
    orig(c);
    if (off || pc_world_rate() == 30 || time < 0 || scale < 2 || frames < 2) return;
    const s32 rest = time % scale, place = time / scale % frames;
    if (!rest) return;
    s32 next = place + 1;
    if (next >= frames) {
        if (once) return;
        next = 0;
    }
    float a[16], b[16];
    memcpy(a, host(out), 64);
    memcpy(b, host(anim + 48 + (u32)next * 64), 64);
    const float t = (float)rest / (float)scale;
    float m[16];
    for (int row = 0; row < 3; row++) {
        const float *ra = a + row * 4, *rb = b + row * 4;
        float *r = m + row * 4;
        const float la = sqrtf(ra[0] * ra[0] + ra[1] * ra[1] + ra[2] * ra[2]), lb = sqrtf(rb[0] * rb[0] + rb[1] * rb[1] + rb[2] * rb[2]);
        if (la < 1e-6f || lb < 1e-6f) return;
        if ((ra[0] * rb[0] + ra[1] * rb[1] + ra[2] * rb[2]) / (la * lb) < 0.5f) return;      // over 60 degrees: a jump
        float n = 0.0f;
        for (int k = 0; k < 3; k++) r[k] = ra[k] + (rb[k] - ra[k]) * t, n += r[k] * r[k];
        if (n < 1e-12f) return;
        const float want = (la + (lb - la) * t) / sqrtf(n);
        for (int k = 0; k < 3; k++) r[k] *= want;
        r[3] = ra[3] + (rb[3] - ra[3]) * t;
    }
    for (int k = 0; k < 4; k++) m[12 + k] = a[12 + k] + (b[12 + k] - a[12 + k]) * t;
    memcpy(host(out), m, 64);
    if (!told) {
        told = true;
        fprintf(stderr, "rigid60: %s between its places %d and %d (%d of %d)\n", (const char *)host(anim + 16), place, next, rest, scale);
    }
}

// tCopManager::IsCopNearby (0x225d30) of a car, at the distance tPursuit's check of the player asks it with for a slow car: the manager
// at gp-15620, the distance the float at gp-15592. It only reads.
static bool cop_near(Ctx &c, u32 cops, u32 car)
{
    Ctx saved = c;
    c.r[4].d[0] = (u64)(s64)(s32)cops;
    c.r[5].d[0] = (u64)(s64)(s32)car;
    c.f[12].u = LW(c.r[28].w[0] - 15592);
    c.r[29].d[0] -= 0x200;
    ps2_call(c, 0x225d30);
    const bool near = c.r[2].w[0] != 0;
    c = saved;
    return near;
}

// A reset during a chase (after spartaque12's pull request 10 to the release repository). RealDriver::JoyHandler_ResetCar puts the car
// back on the road (Car::ResetToRoutePoint, 0x132f20), which marks it as just reset, car+2140 = 2, counted down by Car::Drive.
// tPursuit::IsChasedCarStoppable (0x22bea0) takes a blinking car with that mark for busted, with no cop near or speed asked, so on the
// PS2 a reset is an arrest for as long as the chase lasts, the cops long out of sight. Here it is an arrest only with a cop within the
// bust's distance when the reset is asked; else the mark is put back as it was: the car still goes back and blinks, the chase goes on.
// The mark is read by nothing else but the replay's snapshot. The cops are asked only when the handler is going to reset: a press (a2's
// low byte), nothing at driver+572, a car with a player (car+24), a cop manager; whether the player may reset (Player::IsAllowedToReset)
// is left to the handler, as without a reset the mark stays as it was anyway. HP2_PS2RESET: the PS2's way. Never in the attract demo
// (RCSTATE_REPLAY_DEMO_MODE, a PS2 recording).
void HOOK_JoyHandler_ResetCar__10RealDriver12JoystickPort8JoyEventUcPv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], rc = LW(gp - 22216), drv = c.r[7].w[0], cops = LW(gp - 15620);
    static const bool ps2 = getenv("HP2_PS2RESET") != nullptr;
    const u32 car = drv ? LW(drv + 560) : 0;
    if (ps2 || (rc && LW(rc) == 9) || !cops || !car || LW(drv + 572) || !(c.r[6].w[0] & 255) || !LW(car + 24) || cop_near(c, cops, car)) {
        orig(c);
        return;
    }
    const u32 was = LW(car + 2140);
    orig(c);
    SW(car + 2140, was);
}

void HOOK_Think__15AICarControllerf(Ctx &c, void (*orig)(Ctx &))
{
    struct Logged {                         // TEMP HP2_AILOG=1: the racers' (and whoever else thinks here) places across their lines
        Ctx &c;
        u32 driver;
        ~Logged()
        {
            static const bool on = getenv("HP2_AILOG") != nullptr;
            if (on) ai_line_log(c, driver, "ai");
        }
    } logged{c, c.r[4].w[0]};
    const u32 gp = c.r[28].w[0], rc = LW(gp - 22216);
    // the attract demo (RCSTATE_REPLAY_DEMO_MODE) is a PS2 recording, its racers' thinking that of 30 frames; a replay made here thinks as it
    // was made
    if (pc_world_rate() == 30 || (rc && LW(rc) == 9)) {
        orig(c);
        return;
    }
    const u32 world = LW(gp - 22120), car = LW(c.r[4].w[0]);
    const int first = (int)LW(world + 32), count = (int)LW(world + 36) - first;
    int me = -1;
    for (int i = 0; i < count && i < 8; i++)
        if (LW(world + 44 + (u32)(first + i) * 4) == car) me = i;
    if (me < 0) {                   // traffic and cops: their own timing
        orig(c);
        return;
    }
    const s32 real = (s32)LW(gp - 19552);
    // Whose turn: the PS2's steps begun since the frame before. A replay must go on from the count the race had there: a replay starts
    // from a snapshot, and with the count left from wherever the race had got to, its first step gave a racer a turn the recording had
    // not given, or took one away. A racer that thinks at another step drives a little differently, the world leaves the recording, and
    // the game closes the replay. So the count is kept with each snapshot of the race and put back when a replay starts from it
    // (steps60_state, steps60_restore; the snapshot hooks of pcplatform.cpp).
    s64 tick, prev;
    think_ticks(tick, prev);
    bool turn = false;
    if (tick < prev) turn = tick % 8 == me;             // the clock went back: another race
    else if (tick - prev >= 8) turn = true;
    else
        for (s64 t = prev + 1; t <= tick; t++)
            if (t % 8 == me) turn = true;
    const int want = turn ? me : (me + 1) % 8;          // past the last racer, or another's place: no one's or not mine
    s32 fake = real - (((real % 8) - want + 8) % 8);
    if (fake < 0) fake += 8;
    SW(gp - 19552, (u32)fake);
    void steps60_racer_thinks(Ctx &c, void (*orig)(Ctx &));     // steps60.cpp: how long it stays on its belt
    steps60_racer_thinks(c, orig);
    SW(gp - 19552, (u32)real);
}

// ---- the frame malloc buffers ---------------------------------------------------------------
// eDmaDataList::AddData and the rest of a frame's lists take their nodes from one of two halves (bMalloc'd, 1.6 MB each on the PS2);
// when a half is full, AddData adds nothing (FrameMallocFailed). The draw distance and the most detailed models take a race to 1.3 MB of
// it at 200 %, more at 400 %. So the halves live in the PC's memory past 32 MB (ps2.h): 32 MB each, and a frame that still ran out
// doubles them for the next ones, up to 46 MB each. A half grows in place (each has its 46 MB of addresses), so what the other half's
// frame holds does not move. (Until 2026-12-15 64 MB growing to 96: the most a frame took in the limits' log is 1.42 MB at 600 %, and
// the addresses went to the heap's second part, ps2.h kExtHeapOff.) Past them the heap's part, then the scenery's draw table (HOOK_CullView).
static const u32 kFrameHalfStart = 32u << 20, kFrameHalfMax = 46u << 20;
static_assert(2 * kFrameHalfMax <= kExtHeapOff, "the frame halves run into the heap's second part");
static_assert(kExtHeapOff + kExtHeapBytes <= kDrawTableOff, "the heap's second part runs into the scenery's draw table");
static bool g_frame_ext;
static u32 g_frame_mem_peak;                // the most a frame took of its half, for the limits' log

static bool frame_halves(u32 size)
{
    return ext_commit(0, size) && ext_commit(kFrameHalfMax, size);
}

void HOOK_eAllocateFrameMallocBuffers__FUi(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], wanted = c.r[4].w[0];
    if (!frame_halves(kFrameHalfStart)) {
        fprintf(g_hle_log, "native: no memory past 32 MB, the frame buffers are the game's (%u bytes)\n", wanted);
        orig(c);
        return;
    }
    const u32 a = EXT_BASE, b = EXT_BASE + kFrameHalfMax;
    SW(gp - 19320, a);                                      // FrameMemoryBuffer[0]
    SW(gp - 19316, b);                                      // FrameMemoryBuffer[1]
    SW(gp - 19392, kFrameHalfStart);                        // FrameMemoryBufferSize
    SW(gp - 19388, a);                                      // CurrentBufferPos
    SW(gp - 19384, a + kFrameHalfStart);                    // CurrentBufferEnd
    SW(gp - 19376, 0);                                      // FrameMallocAllocNum
    g_frame_ext = true;
    fprintf(g_hle_log, "native: frame buffers 2 x %u MB past 32 MB (the game asked for %u bytes)\n", kFrameHalfStart >> 20, wanted);
}

void HOOK_eFreeFrameMallocBuffers__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_frame_ext) {
        orig(c);
        return;
    }
    const u32 gp = c.r[28].w[0];
    for (int off : {19320, 19316, 19392, 19388, 19384, 19376}) SW(gp - (u32)off, 0);
    g_frame_ext = false;                                    // the memory stays committed for the next allocation
}

void HOOK_eSwapFrameMallocBuffers__Fv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0];
    if (g_frame_ext) {                                      // what this frame took of its half (the limits' log)
        const u32 size = LW(gp - 19392), pos = LW(gp - 19388), end = LW(gp - 19384);
        if (end >= pos && end - pos <= size) {
            const u32 used = size - (end - pos) + (LW(gp - 19372) ? LW(gp - 19368) : 0);
            if (used > g_frame_mem_peak) g_frame_mem_peak = used;
        }
    }
    if (g_frame_ext && LW(gp - 19372)) {                    // FrameMallocFailed: this frame lost some of its lists
        const u32 size = LW(gp - 19392), short_by = LW(gp - 19368);
        u32 grown = size;
        while (grown < kFrameHalfMax && grown < size + short_by * 2) grown = std::min(grown * 2, kFrameHalfMax);
        if (grown > size && frame_halves(grown)) {
            SW(gp - 19392, grown);
            fprintf(g_hle_log, "native: a frame's lists ran %u bytes past %u MB, the frame buffers are now 2 x %u MB\n", short_by, size >> 20,
                    grown >> 20);
        } else {
            static bool told;
            if (!told) fprintf(g_hle_log, "native: a frame's lists ran %u bytes past %u MB, the frame buffers cannot grow\n", short_by, size >> 20);
            told = true;
        }
    }
    orig(c);
}

// Object Detail at its most: ForceCarLOD and ForceTireLOD (carrender.c) are 0, not -1, the game's choice by the car's size; and a car
// that shows its driver does so at any size (0x32fc30, gp-0x5cc0, read only by CarRenderInfo::Render). The car screens set the first two
// and put them back themselves, around their own drawing.
static constexpr u32 kDriversAlways = 0x32fc30, kForceCarLod = 0x32fc60, kForceTireLod = 0x32fc64;
static bool g_forced_here;
static void car_detail()
{
    SW(kDriversAlways, g_cfg.max_detail ? 1 : 0);
    if (g_cfg.max_detail) {
        if (static_cast<s32>(LW(kForceCarLod)) == -1 && static_cast<s32>(LW(kForceTireLod)) == -1) {
            SW(kForceCarLod, 0);
            SW(kForceTireLod, 0);
            g_forced_here = true;
        }
    } else if (g_forced_here) {
        SW(kForceCarLod, static_cast<u32>(-1));
        SW(kForceTireLod, static_cast<u32>(-1));
        g_forced_here = false;
    }
}

CarDetailBySize::CarDetailBySize(bool wanted) : on_(wanted && g_cfg.max_detail)
{
    if (!on_) return;
    drivers_ = LW(kDriversAlways), car_ = LW(kForceCarLod), tire_ = LW(kForceTireLod);
    SW(kDriversAlways, 0);
    if (g_forced_here && car_ == 0 && tire_ == 0) SW(kForceCarLod, static_cast<u32>(-1)), SW(kForceTireLod, static_cast<u32>(-1));
}
CarDetailBySize::~CarDetailBySize()
{
    if (on_) SW(kDriversAlways, drivers_), SW(kForceCarLod, car_), SW(kForceTireLod, tire_);
}

// ---- the limits' log -----------------------------------------------------------------------------
// For the makers of mods: how full the game's own memory and pools got at their fullest, against their size. One line in speed.log
// each 1800 frames of a race, and only when one of them has got fuller than the last line said. A pool that is full makes nothing
// more until something of it has gone; the heap has no such mercy: the least that was left is what to watch.
//
// And the memory itself ("memory:"): the PS2's 28.7 MB and the 100 past them, at a race's start and then whenever more of it is taken
// (the user, 2026-12-25: "the use of memory in the log, to see whether the game can use the 128 MB").
static void memory_log(u32 gp, const char *when)
{
    const HeapUse u = pc_heap_use(gp);
    const auto mb = [](u32 bytes) { return bytes / 1048576.0; };
    fprintf(g_hle_log, "memory: %s: %.2f MB in use of %.1f: %.2f of the PS2's %.1f (largest free block %.2f), %.2f of %.0f past 32 MB (%.2f at the most); past 32 MB is for %s\n", when,
            mb(u.ps2_used + u.far_used), mb(u.ps2_size + u.far_size), mb(u.ps2_used), mb(u.ps2_size), mb(u.ps2_block), mb(u.far_used), mb(u.far_size), mb(u.far_most),
            u.far_for_all ? "the whole game (memory_128=1)" : "the port's own additions only (memory_128=0)");
    fflush(g_hle_log);
}

static void memory_frame(u32 gp)
{
    static bool racing;
    static u32 frames, told, most;
    if (const bool now = pc_racing(); now != racing) {
        racing = now, frames = 0, most = 0;
        if (!now) return;
        memory_log(gp, "a race has loaded");
        const HeapUse u = pc_heap_use(gp);
        told = u.ps2_used + u.far_used;
    }
    if (!racing) return;
    if (frames % 64 == 0) {
        const HeapUse u = pc_heap_use(gp);
        most = std::max(most, u.ps2_used + u.far_used);
    }
    if (++frames % 1800 || most < told + (64 << 10)) return;
    told = most;
    memory_log(gp, "in the race");
}

// Whether the blocks of the game's heap are whole (pcheap.h): some microseconds, two to four times a second and more at a higher rate.
static void guard_frame(u32 gp)
{
    static u32 frames;
    if (frames++ % 32) return;
    if (frames == 1) fprintf(g_hle_log, "heap guard: the headers of the heap's blocks are looked at every 32 frames\n");
    char when[48];
    snprintf(when, sizeof when, "%s, frame %u", pc_racing() ? "in a race" : "in the menus", g_frame_no);
    pc_heap_guard(gp, when);
}

static void limits_frame(Ctx &c)
{
    memory_frame(c.r[28].w[0]);
    guard_frame(c.r[28].w[0]);
    if (!pc_racing()) return;
    static u32 frames, heap_free = ~0u, heap_block = ~0u;
    const u32 gp = c.r[28].w[0];
    if (frames % 64 == 0) {                                 // bCountFreeMemory, bLargestMalloc: they only read
        heap_free = std::min(heap_free, pc_call(0x257988, 0));
        heap_block = std::min(heap_block, pc_call(0x2579b0, 0));
    }
    if (++frames % 1800) return;

    struct Pool {
        const char *name;
        u32 used, size;
    };
    std::array<Pool, 4> pools{{{"particles", 0, 0}, {"particle groups", 0, 0}, {"emitters", 0, 0}, {"knocked-over things", 0, 0}}};
    for (u32 i = 0; i < pools.size(); ++i)                  // afxInit's slot pools, SmokeableSlotPool: MostNumAllocatedSlots, TotalNumSlots
        if (const u32 pool = LW(i < 3 ? gp - 23528 + i * 4 : var::SmokeableSlotPool)) pools[i].used = LW(pool + 0x1c), pools[i].size = LW(pool + 0x2c);

    const game::SnapshotUse snapshots = game::snapshot_use();
    static u32 told_memory, told_free = ~0u, told_block = ~0u, told_snapshot, told_dropped;
    static std::array<u32, 4> told_pools;
    bool news = g_frame_mem_peak > told_memory || heap_free < told_free || heap_block < told_block || snapshots.longest > told_snapshot || snapshots.dropped > told_dropped;
    for (size_t i = 0; i < pools.size(); ++i) news |= pools[i].used > told_pools[i];
    if (!news) return;
    told_memory = g_frame_mem_peak, told_free = heap_free, told_block = heap_block;
    const auto mb = [](u32 bytes) { return bytes / 1048576.0; };
    fprintf(g_hle_log, "limits: frame %u, draw distance %d: frame memory %.2f of %.1f MB; heap least free %.2f MB, its largest block %.2f MB;", g_frame_no,
            g_cfg.draw_distance, mb(g_frame_mem_peak), mb(g_frame_ext ? LW(gp - 19392) : 0), mb(heap_free), mb(heap_block));
    for (size_t i = 0; i < pools.size(); ++i) {
        told_pools[i] = pools[i].used;
        fprintf(g_hle_log, " %s %u of %u;", pools[i].name, pools[i].used, pools[i].size);
    }
    told_snapshot = snapshots.longest, told_dropped = snapshots.dropped;
    fprintf(g_hle_log, " a replay's snapshot %.1f of %.0f KB, %u dropped\n", snapshots.longest / 1024.0, snapshots.room / 1024.0, snapshots.dropped);
    fflush(g_hle_log);
}

void fixes_before_frame(Ctx &c)
{
    car_detail();
    set_frame_rate(c);
    speed_log(c);
    limits_frame(c);
}
