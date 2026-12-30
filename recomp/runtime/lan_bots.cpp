// The computer's racers in a LAN race (recomp/docs/online.md). They have no game of their own: one player's game drives them all, as it drives the opponents of any
// race, and says for them what every game says for its own player: where the car is, the laps, the finish (MSG_BOT). In the others' games they are cars like
// any other player's. Here is whose game that is, which cars they get, and how they keep to the players.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "hw.h"
#include "lan_cars.h"
#include "lan_choice.h"
#include "lan_hub.h"
#include "lan_race.h"
#include "pcmenu.h"

namespace {
const u32 kParameters = 0x31a898;               // TheRaceParameters
const u32 kNoCatchup = 20132;                   // below gp, CarControllerDisableCatchup: 1, and no car of the computer's is made faster or slower
const u32 kKeepsTo = 0x284;                     // AICarController::pCatchupPlayer
int g_keeper = -1;

float lf(u32 at) { float f; const u32 w = LW(at); memcpy(&f, &w, 4); return f; }
int position(u32 racing_car) { return (s8)LB(racing_car + 10); }        // in the race, from 1

// a player's game that has its world, and not only the end of a race on the screen
bool runs(int slot)
{
    const LanRacer &r = g_lan.racers[slot];
    if (!r.in || r.bot || r.left || (r.finish && !r.home())) return false;
    return slot == g_lan.told.slot ? lan_race_runs() : !(lan_view().done >> slot & 1);
}
bool hosts(int slot)
{
    for (const LanSeat &s : g_lan.told.seats) if (s.slot == slot) return s.host;
    return false;
}
// In every game the same one, a word about who is gone apart: a racer's before the police's, whose race has no laps; the host's; then by the slots
int whose()
{
    int best = -1, worth = 0;
    for (int s = 0; s < kLanSeats; s++) {
        const int its = runs(s) ? 1 + 2 * !lan_is_cop(s) + hosts(s) : 0;
        if (its > worth) best = s, worth = its;
    }
    return best;
}
}   // namespace

void lan_bots_begin() { g_keeper = -1; }
void lan_bots_step()
{
    const int now = whose();
    if (now == g_keeper) return;
    if (g_keeper == g_lan.told.slot) for (int s = 0; s < kLanSeats; s++) if (g_lan.racers[s].bot) lan_police_lets_go(s);
    g_keeper = now;
    lan_cars_keeper(now);
}
bool lan_our_bot(int slot) { return g_lan.racers[slot].bot && g_keeper == g_lan.told.slot; }
bool lan_the_last_player()
{
    for (int s = 0; s < kLanSeats; s++) if (s != g_lan.told.slot && runs(s)) return false;
    return true;
}
void lan_say_of(int slot, const void *message, size_t n)
{
    if (!g_lan.racers[slot].bot) return lan_say(message, n);
    uint8_t m[kLanState] = {MSG_BOT, (uint8_t)g_lan.told.seed, (uint8_t)slot};
    if (kLanBotHead + n > sizeof m) return;
    memcpy(m + kLanBotHead, message, n);
    lan_say(m, kLanBotHead + n);
}

// The race's class is any: each has a car of the class that one of the players has, so that nobody is raced by what they cannot catch. By the race's number, the
// same in every game
LanRide lan_bot_ride(int slot)
{
    LanRules rules = g_lan.told.rules;
    std::vector<int> racers;
    for (int s = 0; s < kLanSeats; s++) if (g_lan.racers[s].in && !g_lan.racers[s].bot && !lan_is_cop(s)) racers.push_back(s);
    if (rules.cls == LAN_ANY_CLASS && rules.car_for_all.empty() && !racers.empty()) {
        const int as = racers[(g_lan.told.seed % 97 + (u32)slot) % racers.size()], type = (int)lan_ride(rules, g_lan.told.seed, as, g_lan.racers[as].car).type;
        for (int cls = LAN_ANY_CLASS + 1; cls < LAN_NFS; cls++) if (lan_class(cls) && lan_in_class(type, cls)) rules.cls = (uint32_t)cls;
    }
    return lan_ride(rules, g_lan.told.seed, slot, "");
}

// StartRace. RaceParameters: +756 OpponentStrength, +760 Boost, a part of what the other switch turns off
void lan_bots_start(bool ours)
{
    const LanRules &rules = g_lan.told.rules;
    const bool honest = ours && !rules.catch_up;
    SW(g_pc_ctx->r[28].w[0] - kNoCatchup, honest);
    if (!ours) return;
    SW(kParameters + 756, std::min(rules.bot_skill, 2u));
    SW(kParameters + 760, !honest);
}

// ---- Catch-up ----------------------------------------------------------------------------------------------------------------------------------------
// The game makes a racer of the computer's faster or slower by how far it is from the player. With two players on one screen the front half of them keeps to the
// one who leads, the others to the one behind (AICarController::DecideBoostFactor), and so it is here with the first and the last of all the players
static u32 keeps_to(u32 racing_car)
{
    u32 front = 0, last = 0;
    int half = 0;
    for (const LanRacingCar &r : lan_racing_cars(g_lan.object)) {
        if (r.slot < 0 || lan_is_cop(r.slot)) continue;
        if (g_lan.racers[r.slot].bot) { half++; continue; }
        if (!g_lan.racers[r.slot].racing()) continue;
        if (!front || position(r.at) < position(front)) front = r.at;
        if (!last || position(r.at) > position(last)) last = r.at;
    }
    if (!front) return 0;
    half /= 2;
    half += position(front) <= half;
    half += last != front && position(last) <= half;
    return position(racing_car) > half ? last : front;
}
// (the controller, the racer's RacingCar, the player's). What follows it in the game goes by how fast our own player is for this road: not for another
void HOOK_CalculateDistanceAndPositionBoost__15AICarControllerP9RacingCarT1PfT3(Ctx &c, void (*orig)(Ctx &))
{
    const u32 to = lan_race() ? keeps_to(c.r[5].w[0]) : 0;
    if (to && to != c.r[6].w[0]) c.r[6].d[0] = sx32(to), SW(c.r[4].w[0] + kKeepsTo, 0);
    orig(c);
}

// World::GetDistanceToClosestPlayer. Out of the player's sight a racer of the computer's goes as on rails, and is put back on the road when it is stuck: the
// functions of AIDriver and AICarController ask this. Nobody else is to see that either
void HOOK_GetDistanceToClosestPlayer__5WorldPC8bVector3(Ctx &c, void (*orig)(Ctx &))
{
    const u32 at = c.r[5].w[0], asks = c.r[31].w[0];
    orig(c);
    if (!lan_race() || !at || !((asks >= 0x190140 && asks < 0x194068) || (asks >= 0x12ffc8 && asks < 0x1308a0))) return;
    const float x = lf(at), y = lf(at + 4);
    for (int s = 0; s < kLanSeats; s++) {
        const LanRacer &r = g_lan.racers[s];
        const u32 car = s != g_lan.told.slot && r.in && !r.bot && !r.left && !r.gone ? lan_car(s) : 0;
        if (car) c.f[0].f = std::min(c.f[0].f, std::hypot(lf(car + 96) - x, lf(car + 100) - y));
    }
}
