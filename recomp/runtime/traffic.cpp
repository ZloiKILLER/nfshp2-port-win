// Options > Extras > Playable Traffic Cars: "Playable traffic cars" v1.4.1, a mod by 379Felipe (thanks there to Xanvier and nlgzrgn),
// as a switch (the user, 2026-11-18). The mod is an xdelta patch of the disc image. Decoded (tools/recomp/make_traffic_patch.py) it
// changes two things on a disc, and both are done here on the unchanged game while the switch is on:
//
//  - The cars' table, the 64 CarTypeInfo of 1376 bytes in the chunk 0x34600 of GLOBAL\GLOBALB.BUN: 846 bytes in 308 runs (the
//    fifteen traffic cars made selectable, their cameras, gauges and handling, the unused skins of five cars and of the cop cars,
//    the bus's behaviour, what the unused ambulance, bus and fire truck need to turn up as traffic). The game keeps the table as it
//    was loaded (gp-20616 points at its first record), so the runs are written straight into it, and back again when the switch
//    goes off. A run is written only where the table has what the disc had (or what the mod puts): all of them or none. The USA and
//    the European disc have the same table and the same runs; a disc with another table is left alone, and the log says so.
//
//  - Five places of the program, here as hooks. The mod could only change single instructions of a finished disc, and two of its
//    places broke the modes they were to help. Those two do here what the mod wanted of them and leave the modes alone (the user,
//    2026-12-24: the mod is to stop breaking the game's modes; the rest of it stays as it is):
//      CarTypeInfo::GetNumAvailableSkins (0x1884b8) and GetAvailableSkin (0x1884d8): a cop car (+1336 is 1) had one skin whatever
//        its record says; the branches for it are taken out, and every cop car has the skins of both discs;
//      BodyDamage::GetVisibleTotalDamage (0x1b50c8): a traffic car has no damage (Car::pCarDamage is null), and the rewards ask for
//        the player's after an event without looking (0x24abd4): a PS2 crashed. The mod answered 0 for every car, which took the
//        dents, the smoke and the loss of speed out of every mode. Here only a car without damage answers 0;
//      You're the Cop on the point-to-point tracks: the game keeps them out of the mode (IsTrackUnavailable, 0x19dd20), and a
//        player alone has no laps there. The mod turned the mode's number (0x30c77c) from 7 to Single Race's 3 as its first screen
//        was left, so its Setup led to a plain race, a chase had laps, after which the racers could not be caught any more, and
//        what came of it was kept as Single Race's. Here the number stays 7: the tracks are let in, and such a track has the one
//        lap that gives it a finish (FrontendDatabase::StartRace, 0x184f68). On a circuit the mode is the game's own;
//      and two file names swapped so that the disc's uncompressed GLOBALB.BUN is the one loaded: the port has that file alone.
//
// The records of the traffic cars have zeros where nobody but a racer looks, and the mod left three of them in. They are made up for
// here (the user, 2026-12-24: "fix all three"); the cars that only drive about in the traffic do as they did:
//      no engine sound for the player: the numbers the engine's samples are played with are those of the samples' own car
//        (engine_numbers);
//      the opponents in these cars hardly gained speed out of the player's sight and had a top speed of 0 in the results: a speed limit
//        of 0 is none, as the physics has it (without_limit);
//      Top Speed's 1000 points at the first braking, whatever the speed: a speedometer without a scale gives none (Player::RenderHud).
//
// Nothing of the mod's is in the game's files: with the switch off the game is as it was.
//
// Taken out on the user's word on 2026-11-18 ("I do not like how it behaves") and put back on 2026-11-24 as it was ("let us turn
// this mod on once more: a switch in Extras with the mod's name, and the game warns that it is about to restart"). The switch asks,
// then the game is started again with the setting turned and comes back to Extras (pcsettings.cpp): the table is written at the
// first frame of the menus of that start, before a car is made of it.
#include "challenge_modes.h"
#include "lan.h"
#include "lap_count.h"
#include "pcconfig.h"
#include "pcmenu.h"
#include "ps2.h"
#include "traffic_patch.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

static const u32 kCarTable = 0x3358f0 - 20616;          // gp-20616: the first CarTypeInfo
static const u32 kCarTableBytes = 64 * 1376;
static int g_traffic_in = -1;                           // what the table has: 0 the disc's, 1 the mod's, -1 not looked at yet
static bool g_traffic_refused;                          // the table is not one the runs are for: not asked again

static bool traffic_on() { return g_cfg.traffic_cars != 0 && !g_traffic_refused; }

// The engine as the player of a traffic car hears it (PlayerEngineSound, which nobody else has). The mod names another car's samples for
// it, NewECtr, the Falcon TS50's, and leaves what they are played with at zero: pitch, timbre and the loudness of all twelve voices. With
// the mod in, such a car has the numbers of the car the samples are of: a racing one before a police one (the Crown Victoria has the
// same samples and plays them its own way).
static void engine_numbers(u32 table, bool on)
{
    const u32 kRecord = 1376, kSamples = 816, kFrom = 862, kTo = 948, kUsage = 1336;    // CarTypeInfo; SoundInfo from IdleOffset to TopGearOffset
    static const u8 kNone[kTo - kFrom] = {};
    static bool given[64];
    for (u32 i = 0; i < 64; i++) {
        const u32 car = table + i * kRecord;
        if (!on) {
            if (given[i]) memcpy(host(car + kFrom), kNone, sizeof kNone);
            given[i] = false;
            continue;
        }
        if (LW(car + kUsage) != 2 || !LB(car + kSamples) || memcmp(host(car + kFrom), kNone, sizeof kNone)) continue;
        for (u32 k = 0; k < 2 * 64 && !given[i]; k++) {
            const u32 owner = table + k % 64 * kRecord;
            if (LW(owner + kUsage) != k / 64 || strncmp((const char *)host(owner + kSamples), (const char *)host(car + kSamples), 32)) continue;
            memcpy(host(car + kFrom), host(owner + kFrom), sizeof kNone);
            given[i] = true;
        }
    }
}

// something of the game's heap, whole: that goes past 32 MB (ps2.h), and the cars' table with the extra cars in it lies there
static bool in_heap(u32 at, u32 bytes) { return at >= 0x100000 && at <= EXT_BASE + g_ext_size - bytes; }

// the table to the mod's bytes or back to the disc's; false: it is not there yet, or not the table the runs are for
static bool traffic_table(bool on)
{
    const u32 table = LW(kCarTable);
    if (!in_heap(table, kCarTableBytes)) return false;
    for (const auto &set : kTrafficSets) {
        // every run has the disc's bytes or the mod's: this is the table they were made for
        bool fits = true;
        for (int i = 0; i < set.n && fits; i++) {
            const TrafficRun &r = set.runs[i];
            const u8 *at = host(table + r.at);
            fits = r.at + r.n <= kCarTableBytes && (!memcmp(at, r.was, r.n) || !memcmp(at, r.now, r.n));
        }
        if (!fits) continue;
        for (int i = 0; i < set.n; i++) {
            const TrafficRun &r = set.runs[i];
            memcpy(host(table + r.at), on ? r.now : r.was, r.n);
        }
        engine_numbers(table, on);
        fprintf(stderr, "traffic cars: the cars' table has the %s bytes now (%d runs, the %s disc's set)\n", on ? "mod's" : "disc's", set.n, set.disc);
        g_traffic_in = on ? 1 : 0;
        return true;
    }
    if (!g_traffic_refused) fprintf(stderr, "traffic cars: this disc's cars' table is not one the mod's runs are for: left as it is\n");
    g_traffic_refused = true;
    return false;
}

// Once a frame of the menus (pcsettings.cpp), and when the switch is turned: the table follows the setting. Not in a race: the cars
// there were made from the table as it was.
void traffic_frame()
{
    if (g_traffic_refused || pc_racing()) return;
    const int want = g_cfg.traffic_cars ? 1 : 0;
    if (g_traffic_in == want) return;
    if (g_traffic_in < 0 && !want) {            // never touched and not wanted: nothing to do
        g_traffic_in = 0;
        return;
    }
    traffic_table(want != 0);
}

// ---- the traffic cars as the players' own, in a race on the LAN -----------------------------------------------------------------------------------------
// The game has no name for one of them: GetFullName gives each the first car's, "Chevrolet Corvette Z06". Their colours are all "Metal" to it, and
// beside the race positions, where a car's picture is, they have none. So for as long as such a race goes on they have names and pictures of the port's.
// Which colours a car has, in the order of its skins, was seen on the disc's own; the picture is that of a race car of about that colour.
static const int kTrafficCars = 49, kEveryCar = 64;                     // the cars' numbers: these fifteen are the last
static const u32 kCarRecord = 1376;
struct TrafficPaint { char letter; const char *name; u32 picture; };    // (picture: CarSkinInfo +48)
static const TrafficPaint kPaints[] = {
    {'a', "Grey", 0x0861efde},   {'b', "Blue", 0x4f9966af},      {'c', "Light Blue", 0xf88dbac4}, {'d', "Dark Blue", 0x3990cc51}, {'e', "Beige", 0x92b0689f},  {'g', "Green", 0xe7ae5a2b},
    {'l', "Lilac", 0xf88dbac4},  {'n', "Brown", 0x92b0689f},     {'o', "Orange", 0x53272441},     {'q', "Gold", 0x4f9c302d},      {'r', "Red", 0x95cddf80},    {'s', "Silver", 0xc2fa99bc},
    {'t', "Steel Blue", 0x1d1c88a7}, {'u', "Burgundy", 0xbb9ce393}, {'v', "Olive", 0x92b0689f},   {'w', "White", 0x443fdcc8},     {'y', "Yellow", 0x4f9c302d},
};
static const char *const kTrafficNames[kEveryCar - kTrafficCars][2] = {     // and the letters of its skins
    {"Parcel Van", "wv"},   {"Pickup Truck", "tgroawns"}, {"Sedan", "sywuvced"},   {"Bus", "bra"},          {"SUV", "ntaqlduw"}, {"Minivan", "deargwyc"}, {"Hatchback", "ynbsr"}, {"Hatchback 2", "yownrabg"},
    {"Taxi", "y"},          {"Sedan 2", "vwauqlnd"},      {"Ambulance", "w"},      {"Taxi 2", "y"},         {"Panel Van", "uwtrsb"}, {"Coupe", "arbqoslg"}, {"Fire Truck", "r"},
};
static bool is_traffic(int type) { return type >= kTrafficCars && type < kEveryCar; }
static const TrafficPaint *paint_of(int type, int skin)                 // skin: from 1
{
    const std::string letters = is_traffic(type) ? kTrafficNames[type - kTrafficCars][1] : "";
    if (skin < 1 || skin > (int)letters.size()) return nullptr;
    for (const TrafficPaint &p : kPaints) if (p.letter == letters[(size_t)skin - 1]) return &p;
    return nullptr;
}
const char *traffic_name(int type) { return is_traffic(type) ? kTrafficNames[type - kTrafficCars][0] : nullptr; }
const char *traffic_paint(int type, int skin)
{
    const TrafficPaint *p = paint_of(type, skin);
    return p ? p->name : nullptr;
}

static std::vector<std::pair<u32, u32>> g_pictures_were;                // where one is, and which it was
static bool g_traffic_named;
void traffic_named(bool on)
{
    if (on == g_traffic_named) return;
    g_traffic_named = on;
    for (const auto &p : g_pictures_were) SW(p.first, p.second);
    g_pictures_were.clear();
    if (!on) return;
    // the game's records of the skins: as many as gp-20608 says, 64 bytes each, first the car and the skin's number for it
    const u32 gp = 0x3358f0, count = LW(gp - 20608), skins = LW(gp - 20612);
    if (count > 1024 || !in_heap(skins, count * 64)) return;
    for (u32 at = skins; at < skins + count * 64; at += 64) {
        const TrafficPaint *p = paint_of((int)LW(at), (int)LW(at + 4));
        if (!p) continue;
        g_pictures_were.push_back({at + 48, LW(at + 48)});
        SW(at + 48, p->picture);
    }
}
void HOOK_GetFullName__11CarTypeInfo(Ctx &c, void (*orig)(Ctx &))
{
    static std::map<const char *, u32> in_the_game;                     // the names there
    const u32 first = LW(kCarTable), car = c.r[4].w[0];
    const char *name = g_traffic_named && car >= first ? traffic_name((int)((car - first) / kCarRecord)) : nullptr;
    if (!name) return orig(c);
    u32 &there = in_the_game[name];
    if (!there) there = pc_keep((u32)strlen(name) + 1), memcpy(host(there), name, strlen(name) + 1);
    c.r[2].d[0] = (u64)(s64)(s32)there;
}

// false: the disc's table is another, the switch does nothing (for the menu's hint)
bool traffic_available() { return !g_traffic_refused; }
// the mod is on and its cars are in the table: a player can have one (races on the LAN)
bool traffic_playable() { return traffic_on() && g_traffic_in == 1; }

void HOOK_GetNumAvailableSkins__11CarTypeInfo(Ctx &c, void (*orig)(Ctx &))
{
    const u32 info = c.r[4].w[0];
    if (!traffic_on() || g_traffic_in != 1 || LW(info + 1336) != 1) {
        orig(c);
        return;
    }
    const u32 was = LW(info + 1336);            // as for any other car: the record's own count
    SW(info + 1336, 0);
    orig(c);
    SW(info + 1336, was);
}

void HOOK_GetAvailableSkin__11CarTypeInfoi(Ctx &c, void (*orig)(Ctx &))
{
    const u32 info = c.r[4].w[0];
    if (!traffic_on() || g_traffic_in != 1 || LW(info + 1336) != 1) {
        orig(c);
        return;
    }
    const u32 was = LW(info + 1336);
    SW(info + 1336, 0);
    orig(c);
    SW(info + 1336, was);
}

// A car without damage: the object is asked for eight bytes into a null CarDamage. The program and everything it makes lie from 1 MB up.
void HOOK_GetVisibleTotalDamage__10BodyDamage(Ctx &c, void (*orig)(Ctx &))
{
    if (c.r[4].w[0] < 0x100000) c.f[0].f = 0.0f;
    else orig(c);
}

// You're the Cop (Fred.GameType 7) while the mod is in
static bool cop_mode_with_mod()
{
    const u32 kGameType = 0x2fc050 + 0x1072c;
    return traffic_on() && g_traffic_in == 1 && LW(kGameType) == 7;
}

// Whether the mode does not take a track: the track screen's list is built by it. The point-to-point ones are all it keeps out.
// (Extras > More Challenge Modes keeps out some of its own: challenge_modes.cpp.)
void HOOK_IsTrackUnavailable__Fii(Ctx &c, void (*orig)(Ctx &))
{
    const int track = (int)c.r[4].w[0];
    if (cop_mode_with_mod()) c.r[2].d[0] = 0;
    else orig(c);
    if (challenge_modes_no_track(c, track)) c.r[2].d[0] = 1;
}

// The menus are done and the race is to be loaded. The track screen has given a player alone no laps, as a chase round a circuit has
// no end but the clock and the last arrest. A point-to-point track ends by itself: one lap, as the game's Knockout has it on such a
// track, and as the mod's races there had (Race makes one of any number of them).
void HOOK_StartRace__16FrontendDatabase(Ctx &c, void (*orig)(Ctx &))
{
    const u32 kPoint2Point = 0x31a898 + 40, kLaps = 0x31a898 + 44;      // TheRaceParameters
    if (cop_mode_with_mod() && LW(kPoint2Point) && !LW(kLaps)) SW(kLaps, 1);
    challenge_modes_start(c);               // Extras > More Challenge Modes
    lap_count_start();                      // Extras > Any Lap Count
    lan_start_race(c, orig);                // a LAN race's own words over these (its laps, its players), then the game's
}

// A racer without a speed limit. The limit of the car's type (+800, mph) is 0 for the fifteen traffic cars and for no other, and the physics
// takes that for none. Three places take it for a number: with one of 0 a car is always past it, where all it has left to gain speed
// with is the drag of the air. For a racer there is no limit in them either. A car of the traffic keeps its 0: its driver's kind is 3.
static void without_limit(Ctx &c, void (*orig)(Ctx &), u32 car)
{
    const u32 limit = LW(car + 12) + 800, driver = LW(car + 20);
    const bool none = g_traffic_in == 1 && !LW(limit) && LW(driver + 8) != 3;
    if (none) SW(limit, 0x501502f9);            // 1e10
    orig(c);
    if (none) SW(limit, 0);
}

// How fast a car can gain speed: all there is to it on the belt, where opponents out of the player's sight are moved without physics
void HOOK_CalculateMaxAcceleration__FP3Carf(Ctx &c, void (*orig)(Ctx &)) { without_limit(c, orig, c.r[4].w[0]); }

// An opponent's top speed, as it is kept through the race and as the results have it (a RacingCar begins with its car)
void steps60_lap_counts(Ctx &c, void (*orig)(Ctx &));       // recomp/renderer/game/steps60.cpp: the laps a second it makes
void HOOK_UpdateLapCounts__9RacingCar(Ctx &c, void (*orig)(Ctx &))
{
    static void (*game)(Ctx &);
    game = orig;
    without_limit(c, [](Ctx &c) { steps60_lap_counts(c, game); }, LW(c.r[4].w[0]));
}
void HOOK_Construct__21TransientStatsElementP9RacingCar(Ctx &c, void (*orig)(Ctx &)) { without_limit(c, orig, LW(c.r[5].w[0])); }

// Top Speed is given when a car slows after a speed past nine tenths of its speedometer's scale. The traffic cars' has none (+1276 is 0),
// and any speed was past nine tenths of nothing. What is found here is paid by the next frame's Player::UpdateScoring.
//
// And Leaderboard at Time Only (pcmenu.cpp, issue 116): the leaderboard has the names in place of the gaps in the first 100 of every 500 of
// the world's steps, and nothing else in here reads that count, so while the HUD is made it stands past them. In the same 500, as the driver's
// and the car's name go by turns by it: a car that has not crossed the start line has no gap yet and shows them as before.
void HOOK_RenderHud__6Player(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kWorldTimeFrames = 0x330c84;
    const u32 player = c.r[4].w[0], step = LW(kWorldTimeFrames);
    const bool names = g_cfg.leaderboard_time_only && step % 500 < 100;
    if (names) SW(kWorldTimeFrames, step - step % 500 + 100);
    orig(c);
    if (names) SW(kWorldTimeFrames, step);
    if (lan_race()) g_pc_ctx = &c, lan_arrows(player), lan_leaderboard(player, step % 500 < 100 && !names);
    const u32 type = LW(LW(player + 4) + 12);
    if (g_traffic_in == 1 && !LW(type + 1276)) SW(player + 1636, 0);    // bNewTopSpeed
}
