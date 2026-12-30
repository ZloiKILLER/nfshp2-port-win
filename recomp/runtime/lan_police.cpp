// The police of an ordinary LAN race (lan_police.h has the rules and the message). The game's own police (tCopManager) works in every player's game, for
// that player only: it lays its speed traps ahead of our car, chases ours, blocks the road for ours and gives us the tickets, all of it here, without
// waiting for anybody. The computer's racers are chased by the police of the game that drives them. The police cars it has out are ours, and the others are
// told where they are; theirs stand and drive in our world by their games' messages, and our police leaves them alone. A car of theirs that only waits or
// patrols becomes ours when it sees us speed.
#include "lan_police.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "hw.h"
#include "lan_cars.h"
#include "lan_race.h"
#include "pcmenu.h"
#include "race_mods.h"

namespace {
// tCopManager: +4 how many cops, from +16 on the cops, +80 the list of spike strips, +88 eight pullovers of 28 bytes (+12 it is going on), +0x2874 how
// long each racer is left alone, s
u32 manager() { return LW(0x331bec); }
const u32 kCops = 16, kStrips = 80, kPullovers = 88, kLeftAlone = 0x2874;
// tCop: +4 its Car, +8 its number, +12 what it does and +16 what it is to do from its next step on (eLogicState), +20 more of it: 14, in limbo and ready
enum : u32 { LIMBO = 1, DISABLED = 2, SPEED_TRAP = 3, ROAD_BLOCK = 4, ON_PATROL = 5, HOT_PURSUIT = 6, CAUGHT_SPEEDER = 7, GUARD_LOCATION = 8 };
// Car: +8 its number, +36 how it moves, +40 its CarController, +96 its place, +0x808 the lights, +0x838 the siren, +0x848 its damage, +0x84c the burst
// tyres, a bit each, +0x874 it is on the map
const u32 kLights = 0x808, kSiren = 0x838, kDamage = 0x848, kTyres = 0x84c, kOnTheMap = 0x874;
enum : u32 { NOBODY_DRIVES = 0, COP_DRIVES = 4, MELLOW_MOVEMENT = 4, COP_MOVEMENT = 5 };
const float kInSight = 250;                     // the game's own: a police car comes and goes only where no player is nearer
const int kTheirStrips = 1000;                  // a spike strip's number is its road block's (0 to 63); another player's is this and the slot
const float kLayStrip = 500;                    // theirs is laid once we are this near: the road has to be there under it
const float kSayMs = 250;                       // as often, when no police car is ours and nothing is new

float lf(u32 at) { float f; const u32 w = LW(at); memcpy(&f, &w, 4); return f; }
void sf(u32 at, float f) { u32 w; memcpy(&w, &f, 4); SW(at, w); }

struct Strip {
    bool there = false, laid = false;           // in their world, in ours
    float belt[4] = {};
};
struct Police {
    int count = 0;                              // of this race, 0: none
    PoliceSays says;
    int shown[kPoliceMost];                     // whose game drives it: a slot; -1 ours, or it is not on the road
    Strip strip[kLanSeats];
    double heard[kLanSeats] = {};               // the time of each player's last word
    float say_at = 0;
    PoliceMessage told;
    bool thinks = false;                        // tCopManager::Think is at it
    bool past = false;                          // our game shows a time of the race that is over (lan_world_put_back)
    Police() { std::fill(std::begin(shown), std::end(shown), -1); }
} P;

u32 cop(int k) { return LW(manager() + kCops + 4 * (u32)k); }
u32 car_of(int k) { return LW(cop(k) + 4); }
bool runs() { return P.count && lan_race() && manager(); }
int me() { return g_lan.told.slot; }

// Each game begins with police cars of its own when it takes one: which of them all, for us
int our_first()
{
    int before = 0, players = 0;
    for (int s = 0; s < kLanSeats; s++) if (g_lan.racers[s].in && !g_lan.racers[s].bot) before += s < me(), players++;
    return before * P.count / std::max(players, 1);
}

// what one of our own does
int does(u32 cop)
{
    switch (LW(cop + 16)) {
    case DISABLED: return POLICE_WRECKED;
    case SPEED_TRAP: case GUARD_LOCATION: return POLICE_WAITS;
    case ROAD_BLOCK: return POLICE_BLOCKS;
    case ON_PATROL: return POLICE_PATROLS;
    case HOT_PURSUIT: return POLICE_CHASES;
    case CAUGHT_SPEEDER: return POLICE_TICKETS;
    }
    return POLICE_FREE;
}

// how far the nearest of the other players is from there
float nearest_other(float x, float y)
{
    float least = 1e9f;
    for (int s = 0; s < kLanSeats; s++) {
        const LanRacer &r = g_lan.racers[s];
        const u32 car = s != me() && r.in && !r.bot && !r.left && !r.gone ? lan_car(s) : 0;
        if (car) least = std::min(least, std::hypot(lf(car + 96) - x, lf(car + 100) - y));
    }
    return least;
}
bool in_sight(float x, float y)
{
    const u32 ours = pc_player_car();
    return nearest_other(x, y) < kInSight || (ours && std::hypot(lf(ours + 96) - x, lf(ours + 100) - y) < kInSight);
}

// ---- from one game to another ----------------------------------------------------------------------------------------------------------------------
// One that our police had, or that was nowhere, is shown as another player's game has it. As the game sees it, it guards some place: it is on the road,
// and none of ours to use (tAICop::HandleStateTransitions takes it out of our chase, our road block or its trap)
void theirs_now(int k, int owner)
{
    const u32 c = cop(k), car = car_of(k);
    pc_call(0x22e1f0, c, LW(c + 12), GUARD_LOCATION);                                       // tAICop::HandleStateTransitions
    SW(c + 12, GUARD_LOCATION), SW(c + 16, GUARD_LOCATION);
    pc_call(0x131410, car, NOBODY_DRIVES);                                                  // Car::SetControlMode
    lan_cars_cop(k, car, owner);
    P.shown[k] = owner;
    P.says.does[me()][k] = POLICE_FREE;
}
void police_drives(int k, u32 car)
{
    pc_call(0x131410, car, COP_DRIVES);
    if (const u32 driver = LW(car + 40)) pc_call(0x1a32e8, driver, (u32)k);                 // CopDriver::SetCopIndex
}
// and one of theirs is our own police's again, to do this from its next step on
void ours_now(int k, u32 to_do)
{
    const u32 c = cop(k), car = car_of(k);
    lan_cars_cop(k, car, -1);
    P.shown[k] = -1;
    police_drives(k, car);
    if (LW(car + 36) == MELLOW_MOVEMENT) pc_call(0x131618, car, COP_MOVEMENT);              // Car::SetMovementMode
    SW(c + 12, GUARD_LOCATION), SW(c + 16, to_do);
}

// whose each is, by what everybody says
void share_out()
{
    static const char *const kWords[] = {"waits", "patrols", "is wrecked", "blocks the road", "chases", "writes a ticket"};
    for (int k = 0; k < P.count; k++) {
        const int was = P.shown[k], before = was >= 0 ? P.says.does[was][k] : POLICE_FREE;
        P.says.does[me()][k] = was < 0 ? (int8_t)does(cop(k)) : (int8_t)POLICE_FREE;
        const int owner = P.says.owner(k), now = owner == me() ? -1 : owner;
        if (now == was) continue;
        if (was < 0) theirs_now(k, now);
        else if (now >= 0) lan_cars_cop(k, car_of(k), now), P.shown[k] = now;
        else {
            // it is nobody's. Its player has left perhaps, and it stands in the middle of the road: then it drives off as after a chase
            const u32 car = car_of(k);
            ours_now(k, !in_sight(lf(car + 96), lf(car + 100)) ? LIMBO : before == POLICE_WRECKED ? DISABLED : ON_PATROL);
        }
        fprintf(stderr, "lan: police %d is %s%s%s\n", k, now < 0 ? "nobody else's" : ("slot " + std::to_string(now) + "'s").c_str(), now < 0 ? "" : ": it ", now < 0 ? "" : kWords[P.says.does[now][k]]);
    }
}

// ---- how theirs look ---------------------------------------------------------------------------------------------------------------------------------
void look(int k, uint8_t flags, int was_doing)
{
    const u32 c = cop(k), car = car_of(k);
    const int now = police_does(flags);
    SW(car + kLights, std::min(police_lights(flags), 2u)), SW(car + kSiren, std::min(police_siren(flags), 4u));
    SW(car + kOnTheMap, now == POLICE_CHASES || now == POLICE_TICKETS);
    // the radar detector warns of who waits, not of who chases (tCopManager::GetRadarDetectorIntensity)
    const u32 state = now == POLICE_CHASES || now == POLICE_WRECKED ? DISABLED : GUARD_LOCATION;
    SW(c + 12, state), SW(c + 16, state);
    if (now == was_doing) return;
    if (now == POLICE_WRECKED) { if (const u32 damage = LW(car + kDamage)) pc_call(0x1b5bc8, damage); }       // CarDamage::SetDamageToFull
    else if (was_doing == POLICE_WRECKED) pc_call(0x228750, manager(), car);                // tCopManager::ResetAllDamage
}
// their spike strips, which our car may drive over too
void strips()
{
    const u32 ours = pc_player_car();
    for (int s = 0; s < kLanSeats; s++) {
        Strip &x = P.strip[s];
        if (!x.there && x.laid) pc_call(0x227be8, manager(), (u32)(kTheirStrips + s)), x.laid = false;              // DeleteRoadBlockSpikeStrips
        if (!x.there || x.laid || !ours || std::hypot(x.belt[0] - lf(ours + 96), x.belt[1] - lf(ours + 100)) > kLayStrip) continue;
        const u32 at = (g_pc_ctx->r[29].w[0] - 0x180) & ~15u;                               // (pc_call leaves this much of the stack free)
        for (u32 i = 0; i < 4; i++) sf(at + 4 * i, x.belt[i]);
        const float was = g_pc_ctx->f[12].f;
        g_pc_ctx->f[12].f = -1;                                                             // it lies till it is taken away
        pc_call(0x2276d0, manager(), at, at + 8, (u32)(kTheirStrips + s));                  // AddSpikeStrip
        g_pc_ctx->f[12].f = was;
        x.laid = true;
        fprintf(stderr, "lan: slot %d's road block has a spike strip\n", s);
    }
}
// and ours: tSpikeStrip +0 the next, +8 from, +16 to, +24 its number, +28 it is on its way out
bool our_strip(float *belt)
{
    const u32 end = manager() + kStrips;
    int most = 32;
    for (u32 s = LW(end); s && s != end && most--; s = LW(s)) {
        if (LW(s + 24) >= (u32)kTheirStrips || LW(s + 28)) continue;
        for (u32 i = 0; i < 4; i++) belt[i] = lf(s + 8 + 4 * i);
        return true;
    }
    return false;
}

// One of theirs that waits by the road or patrols, and we come by: it sees us as one of ours would (tAICop::DoSpeedTrapLogic, DoDrivingOnPatrolLogic),
// and is ours from here on. Two players at once: the lower slot has it
void sees_us(int k, u32 c)
{
    const u32 ours = pc_player_car(), car = LW(c + 4);
    const int now = P.says.does[P.shown[k]][k];
    if (police_busy(now) || !ours || lan_me().finish || !lan_cars_gone()) return;
    if (std::hypot(lf(ours + 96) - lf(car + 96), lf(ours + 100) - lf(car + 100)) >= 45 || std::fabs(lf(ours + 104) - lf(car + 104)) >= 2.5f) return;
    const u32 in_view = now == POLICE_WAITS ? 1 : pc_call(0x22ed68, c, ours);               // CanPatrollerSeeThisCar
    if (!pc_call(0x22ea88, c, ours, in_view) || !pc_call(0x225078, manager(), c, ours)) return;     // IsValidPursuitTarget, tCopManager::RequestPursuit
    fprintf(stderr, "lan: police %d was slot %d's and is after us\n", k, P.shown[k]);
    ours_now(k, HOT_PURSUIT);
    P.says.does[me()][k] = POLICE_CHASES;
    P.say_at = 0;
}
u32 pullover(int slot)
{
    const u32 car = lan_car(slot), number = car ? LH(car + 8) : 8;
    return number < 8 ? manager() + kPullovers + 28 * number : 0;
}
void no_chase(int slot)
{
    const u32 car = lan_car(slot), pursuit = car ? pc_call(0x227438, manager(), car) : 0;   // tCopManager::IsBeingPursued
    if (!pursuit) return;
    pc_call(0x22a260, pursuit);                                                             // tPursuit::ReleaseAllCops
    pc_call(0x224560, manager(), pursuit);                                                  // tCopManager::DeletePursuit
}
// whom our police is after: us, and the computer's racers that our game drives
bool ours_to_chase(int slot) { return slot == me() || lan_our_bot(slot); }
}   // namespace

void lan_police_begin(int players)
{
    P = Police();
    P.count = police_cars(g_lan.told.rules.mods & OPT_POLICE, lan_kind(), players);
}
void lan_police_end() { P = Police(); }
bool lan_police() { return runs(); }

// As the menus' race with police has them, but for the helicopter and the barrels of a road block, which would be in one player's world alone.
// RaceParameters: +604 how many cars, +608 they give tickets, +612 road blocks, +616 with barrels, +620 with spikes, +624 the helicopter, +636 the
// tickets before an arrest, +648 how hard they are
void lan_police_start(uint32_t parameters)
{
    for (const u32 at : {604, 608, 612, 616, 620, 624, 636}) SW(parameters + at, 0);
    if (!P.count) return;
    SW(parameters + 604, (u32)P.count), SW(parameters + 608, 1), SW(parameters + 612, 1), SW(parameters + 620, 1), SW(parameters + 636, 2), SW(parameters + 648, 1);
    fprintf(stderr, "lan: %d police cars\n", P.count);
}

// before the world's step, after the others' words
void lan_police_before()
{
    if (!runs() || !lan_cars_gone() || P.past) return;
    P.count = std::min(P.count, (int)LW(manager() + 4));
    for (int s = 0; s < kLanSeats; s++) if (s != me() && !lan_cars_plays(s)) P.says.gone(s), P.strip[s].there = false;
    share_out();
    strips();
}

void lan_police_came(int from, const uint8_t *data, size_t n, double arrived)
{
    if (!runs() || !lan_cars_gone() || P.past || from == me() || n > sizeof(PoliceMessage)) return;
    PoliceMessage m;
    memcpy(&m, data, n);
    const double t = lan_cars_times(from, data, arrived);
    if (t < P.heard[from]) return;                                                          // (it came round a later one)
    P.heard[from] = t;
    int8_t was[kPoliceMost];
    memcpy(was, P.says.does[from], sizeof was);
    P.says.gone(from);
    for (int i = 0; i < m.count; i++) P.says.does[from][m.car[i].k] = (int8_t)police_does(m.car[i].flags);
    share_out();
    for (int i = 0; i < m.count; i++) {
        const TrafficCar28 c = m.car[i];
        if (c.k >= P.count || P.shown[c.k] != from) continue;
        lan_cars_cop_state(c.k, c, t);
        look(c.k, c.flags, was[c.k]);
    }
    Strip &x = P.strip[from];
    float belt[4];
    memcpy(belt, data + offsetof(PoliceMessage, belt), sizeof belt);
    if (x.laid && (!m.strip || memcmp(belt, x.belt, sizeof belt))) x.there = false, strips();
    x.there = m.strip, memcpy(x.belt, belt, sizeof belt);
}

// with our car's place, after the step
void lan_police_say(const float *times)
{
    if (!runs()) return;
    PoliceMessage m;
    m.seed = (uint8_t)g_lan.told.seed;
    memcpy((uint8_t *)&m + offsetof(PoliceMessage, times), times, sizeof m.times);
    float belt[4] = {};
    m.strip = !P.past && our_strip(belt);
    memcpy((uint8_t *)&m + offsetof(PoliceMessage, belt), belt, sizeof belt);
    for (int k = 0; k < P.count && !P.past; k++) {
        const int now = P.shown[k] < 0 ? does(cop(k)) : POLICE_FREE;
        if (now == POLICE_FREE) continue;
        const u32 car = car_of(k);
        TrafficCar28 c = lan_cars_packed(car);
        c.k = (uint8_t)k, c.flags = police_flags(LW(car + kLights), LW(car + kSiren), now);
        m.car[m.count++] = c;
    }
    const float now = lan_race_ms();
    if (!m.count && !P.told.count && m.strip == P.told.strip && now < P.say_at) return;
    P.told = m, P.say_at = now + kSayMs;
    lan_say(&m, m.size());
}

// after the step: the race is over for one that it is after, and so is the chase
void lan_police_step()
{
    if (!runs() || P.past) return;
    for (int s = 0; s < kLanSeats; s++) if (g_lan.racers[s].finish && ours_to_chase(s) && !lan_police_holds(s)) no_chase(s);
}
// Another game drives this one from now on
void lan_police_lets_go(int slot)
{
    if (!runs() || P.past || !lan_cars_gone()) return;
    if (lan_police_holds(slot)) for (const u32 at : {12, 20, 24}) SW(pullover(slot) + at, 0);
    no_chase(slot);
}
// Behind the results the game shows the best moments of the race: it puts its world back to each, and a police car that another player had then is
// without a driver again. No game tells any more where that one was, and the game itself takes each for its own, down to writing into its driver: so each has
// its driver, and stands where it was or goes on as the game wants. From here on the others are told that we have none
void lan_world_put_back(Ctx &c)
{
    if (!runs()) return;
    g_pc_ctx = &c;
    if (!P.past) fprintf(stderr, "lan: the race's best moments: all the police are our game's\n");
    P.past = true;
    for (int k = 0; k < P.count; k++) {
        const u32 car = car_of(k);
        if (P.shown[k] >= 0) lan_cars_cop(k, car, -1), P.shown[k] = -1;
        if (LW(car + 32) != COP_DRIVES) police_drives(k, car);
    }
}
// a ticket is being written, or an arrest is made: a scene that has to come to its end
bool lan_police_holds(int slot)
{
    const u32 p = runs() ? pullover(slot) : 0;
    return p && LW(p + 12);
}

// ---- the game's own functions --------------------------------------------------------------------------------------------------------------------------
void HOOK_Think__11tCopManager(Ctx &c, void (*orig)(Ctx &))
{
    if (!runs()) return orig(c);
    g_pc_ctx = &c;
    // the others are left alone, as somebody who has just been caught is
    const float kAlways = 1000;
    for (int s = 0; s < kLanSeats; s++) {
        const u32 car = s != me() && g_lan.racers[s].in ? lan_car(s) : 0, number = car ? LH(car + 8) : 8, at = manager() + kLeftAlone + 4 * number;
        if (number >= 8) continue;
        if (!ours_to_chase(s) || g_lan.racers[s].finish) sf(at, kAlways);
        else if (lf(at) > kAlways / 2) sf(at, 0);                                           // (another game drove it a moment ago)
    }
    P.thinks = true;
    orig(c);
    P.thinks = false;
}
void HOOK_Think__6tAICop(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], k = LW(self + 8);
    if (!runs() || k >= (u32)P.count || P.shown[k] < 0) return orig(c);
    g_pc_ctx = &c;
    sees_us((int)k, self);
}
// One for a speed trap: the game takes the first that is free. In every game that would be the same one, and all but one player would lose their trap
void HOOK_FindCopForSpeedTrap__11tCopManager(Ctx &c, void (*orig)(Ctx &))
{
    if (!runs()) return orig(c);
    u32 found = 0;
    for (int i = 0; i < P.count && !found; i++)
        if (const u32 one = cop((our_first() + i) % P.count); LW(one + 16) == LIMBO && LW(one + 20) == 14) found = one;
    c.r[2].d[0] = sx32(found);
}
// World::GetDistanceToClosestPlayer: the police asks it before a car comes or goes, a trap or a road block is laid. No player is to see that
void HOOK_GetDistanceToClosestPlayer__5WorldPC8bVector2(Ctx &c, void (*orig)(Ctx &))
{
    const u32 at = c.r[5].w[0];
    if (!P.thinks || !at) return orig(c);
    const float x = lf(at), y = lf(at + 4);
    orig(c);
    c.f[0].f = std::min(c.f[0].f, nearest_other(x, y));
}
// Which cars drive over a spike strip: what another's game drives is that one's to ask about. Meanwhile all its tyres are burst already
void HOOK_MonitorSpikeBelts__11tCopManager(Ctx &c, void (*orig)(Ctx &))
{
    if (!runs()) return orig(c);
    struct { u32 at; u8 was; } kept[kLanSeats + kPoliceMost];
    int n = 0;
    const auto hold = [&](u32 car) { if (car) kept[n++] = {car + kTyres, LB(car + kTyres)}, SB(car + kTyres, 15); };
    for (int s = 0; s < kLanSeats; s++) if (s != me() && g_lan.racers[s].in && (!lan_our_bot(s) || g_lan.racers[s].finish)) hold(lan_car(s));
    for (int k = 0; k < P.count; k++) if (P.shown[k] >= 0) hold(car_of(k));
    orig(c);
    while (n--) SB(kept[n].at, kept[n].was);
}
// Who writes the ticket. With nobody at hand the game takes its first police car, wherever it is, which may be another player's: one of ours then,
// or one that is not on the road; 0: there is none, and there is no ticket (HOOK_CreatePullover)
void HOOK_GetArrestingOfficer__11tCopManagerP8tPursuit(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    if (!runs()) return;
    const u32 at = c.r[2].w[0], k = at ? LW(at + 8) : kPoliceMost;
    if (k < (u32)P.count && P.shown[k] < 0) return;
    u32 officer = 0;
    for (int i = 0; i < P.count; i++) if (P.shown[i] < 0 && (!officer || LW(cop(i) + 16) == LIMBO)) officer = cop(i);
    c.r[2].d[0] = sx32(officer);
}
bool lan_police_officer(uint32_t self, uint32_t pursuit) { return pc_call(0x225c40, self, pursuit) != 0; }
