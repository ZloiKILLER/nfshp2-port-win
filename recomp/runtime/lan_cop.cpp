// Be the Cop on the LAN, with one player as the police or two. Each of them plays the game's own Be the Cop (tCopManager: the horn picks whom to chase, who
// is stopped is arrested) with the players in the racers' places; the racers have an ordinary race with the police's cars on the road, no racers of it.
// What a cop's game knows comes to the others by messages (LanCopSays): whom it chases, how beaten up each car is by it, who is arrested. Two cops have one
// job: their blows add up, an arrest by one is an arrest for both, their time is the same, and they win or lose together.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "hw.h"
#include "lan_cars.h"
#include "lan_race.h"
#include "pcmenu.h"

namespace {
const u32 kParameters = 0x31a898, kObjective = 0xecd11;         // TheRaceParameters; the line that says what the police's player has to do
const float kMinutes = 1.5f;                    // the police has this many times what the laps take, as the game with two players has it
const float kSayMs = 200;
const float kBetweenCops = 9;                   // metres: the second begins behind the first
// tCopManager: +12 which of the cops from +16 is the player's (a tCop: its pursuit first), +88 eight pullovers of 28 bytes (+12 it is on, +20 it is an
// arrest, +24 the word for it is on the screen), +0x2040 how many places the police may begin from, +0x2044 those, 28 bytes each (+4 where, x and y, +12
// which way the road goes there), +0x28b4 how beaten up each car is (1: it stops), +0x28ec how hard, +0x28f0 the time left, s, +0x2900 the arrests made
u32 manager() { return LW(0x331bec); }
const u32 kPullovers = 88, kDamage = 0x28b4, kHardness = 0x28ec, kTimeLeft = 0x28f0, kArrests = 0x2900, kPlaces = 0x2040;
// Car: +8 its number, +0x45c and +0x460 how little its tyres and its engine are worth, +0x808 the police's lights, +0x838 the siren, +0x848 its damage
const u32 kLights = 0x808, kSiren = 0x838;

float lf(u32 at) { float f; const u32 w = LW(at); memcpy(&f, &w, 4); return f; }
void sf(u32 at, float f) { u32 w; memcpy(&w, &f, 4); SW(at, w); }

struct Cops {
    float say_at = 0;
    LanCopSays says[kLanSeats];                 // the last that has come from each
    int after[kLanSeats];                       // whom each chased then
    // the other cop, in a cop's game
    SharedDamage damage[kLanSeats];
    CopClock clock;
    Cops() { std::fill(std::begin(after), std::end(after), -1); }
} g_cop;
int the_other_cop()                             // -1: there is none, or not any more
{
    for (int s = 0; s < kLanSeats; s++) if (lan_is_cop(s) && s != g_lan.told.slot && g_lan.racers[s].racing()) return s;
    return -1;
}

u32 damage_at(u32 car) { return manager() + kDamage + 4 * (u32)std::clamp((int)(s16)LH(car + 8), 0, 13); }
u32 pullover_of(u32 car) { const u32 number = LH(car + 8); return number < 8 ? manager() + kPullovers + 28 * number : 0; }

// ---- the police's own game
bool arresting(u32 ours)                        // the game's clock stands still then
{
    for (u32 i = 0; i < 8; i++) if (i != LH(ours + 8) && LW(manager() + kPullovers + 28 * i + 12)) return true;
    return false;
}
void say_how_it_goes(u32 ours)
{
    LanCopSays m;
    m.seed = (uint8_t)g_lan.told.seed;
    m.lights = (uint8_t)((LW(ours + kLights) & 3) | (LW(ours + kSiren) ? 4 : 0) | (arresting(ours) ? 8 : 0));
    m.seconds = std::clamp(lf(manager() + kTimeLeft), 0.0f, 30000.0f);
    for (int s = 0; s < kLanSeats; s++) {
        const LanRacer &p = g_lan.racers[s];
        const u32 car = p.in && !lan_is_cop(s) ? lan_car(s) : 0;
        if (!car) continue;
        if (p.finish == kArrested) m.arrested |= (uint8_t)(1u << s);
        else if (!p.gone && pc_call(0x227438, manager(), car)) m.chases = (int8_t)s;        // tCopManager::IsBeingPursued
        m.damage[s] = damage_byte(g_cop.damage[s].own(lf(damage_at(car))));
    }
    lan_say(&m, sizeof m);
}
// The game ends it with the last arrest, or as the time is up. It does not know of who got home or left
void is_it_over(u32 ours)
{
    int racing = 0, arrested = 0, away = 0;
    for (int s = 0; s < kLanSeats; s++) {
        const LanRacer &p = g_lan.racers[s];
        if (!p.in || lan_is_cop(s)) continue;
        if (p.finish == kArrested) arrested++;
        else if (p.racing()) racing++;
        else if (!p.left) away++;
    }
    if (racing || lan_me().finish) return;
    const bool won = arrested && !away;
    lan_finish_car(ours, 0xFFFFFFFFu, false, won ? FINISH_COP_WON : FINISH_COP_LOST);
    pc_call(0x207648, 1, 0, won ? 1 : 2, (u32)arrested);                                    // PlayBeACopFinishSpeech
}
// what the other cop has said: its blows count as ours do
void share_the_damage(int from)
{
    for (int s = 0; s < kLanSeats; s++) {
        const LanRacer &p = g_lan.racers[s];
        const u32 car = p.racing() && !p.gone && !lan_is_cop(s) ? lan_car(s) : 0;
        if (car) sf(damage_at(car), g_cop.damage[s].with(lf(damage_at(car)), g_cop.says[from].damage[s]));
    }
}
// ---- everybody's
void lights_of_the_others()
{
    for (int s = 0; s < kLanSeats; s++) {
        const u32 car = lan_is_cop(s) && s != g_lan.told.slot && !g_lan.racers[s].gone ? lan_car(s) : 0;
        if (car) SW(car + kLights, std::min(g_cop.says[s].lights & 3, 2)), SW(car + kSiren, g_cop.says[s].lights >> 2 & 1);
    }
}
// ---- a racer's
// beaten up: as the game's Be the Cop for two does it to the player who is chased (BeACopThink), and that for one to a racer of the computer's
void drive_beaten_up(int slot)
{
    int damage_all = 0;
    for (const LanCopSays &m : g_cop.says) damage_all += m.damage[slot];
    const u32 car = g_lan.racers[slot].finish || damage_all < kBeatenUp ? 0 : lan_car(slot);
    if (!car) return;
    if (const u32 damage = LW(car + 0x848)) pc_call(0x1b5bc8, damage);                      // SetDamageToFull
    if (slot == g_lan.told.slot) sf(car + 0x45c, 1 - 0.0125f), sf(car + 0x460, 0.75f);
    else if (LW(car + 32) == 2 && lf(car + 0x3e0) != 0.4f) {
        const float was = g_pc_ctx->f[12].f;
        g_pc_ctx->f[12].f = 0.4f;
        pc_call(0x193758, LW(car + 40));                                                    // AICarController::ForceBoost
        g_pc_ctx->f[12].f = was;
    }
}
}   // namespace

void lan_cop_begin() { g_cop = Cops(); }

// The parameters as the game's own Be the Cop has them for one player, but the road blocks and the helicopter: those are cars of the police's world
// alone. RaceParameters: +44 the laps (none: the police does not race), +80 there is something to do, +84 what, +604 how many police cars, +608 they
// arrest, +628 Be the Cop, +632 the time begins anew after an arrest, +636 the tickets before one, +640 the road blocks, +644 the helicopter's attacks
void lan_cop_start(u32 parameters)
{
    SW(parameters + 44, 0), SW(parameters + 604, 1), SW(parameters + 608, 1), SW(parameters + 628, 1);
    for (const u32 none : {632, 636, 640, 644}) SW(parameters + none, 0);
    if (const u32 text = pc_call(0x21e560, kObjective)) {                                   // GetTranslatedString
        SW(parameters + 80, 1);
        snprintf((char *)host(parameters + 84), 512, "%s", pc_str(text).c_str());
    }
}
void lan_cop_lights()
{
    const u32 table = g_lan.object ? LW(g_lan.object + 1712) : 0;                           // Race: the times around the track, the whole of it first
    if (!manager() || !table) return;
    const float seconds = lf(table) * (float)g_lan.told.rules.laps * kMinutes;
    sf(manager() + kTimeLeft, seconds), SW(manager() + kHardness, 1);
    SW(kParameters + 36, (u32)(seconds * 4000));                                            // what the game takes for the time it had
    fprintf(stderr, "lan: the police has %.0f s\n", seconds);
}

void lan_cop_step(float now)
{
    if (!lan_be_the_cop() || !lan_cars_gone() || !lan_between(LAN_DRIVES, LAN_FINISHED)) return;
    lights_of_the_others();
    if (!lan_we_are_the_cop()) {
        for (int s = 0; s < kLanSeats; s++) if (s == g_lan.told.slot || lan_our_bot(s)) drive_beaten_up(s);
        return;
    }
    const u32 ours = pc_player_car();
    if (!ours || !manager()) return;
    if (the_other_cop() >= 0 && !lan_me().finish)
        if (const float left = lf(manager() + kTimeLeft), both = g_cop.clock.keep(left, now); both != left) sf(manager() + kTimeLeft, both);
    is_it_over(ours);
    if (now >= g_cop.say_at) g_cop.say_at = now + kSayMs, say_how_it_goes(ours);
}
void lan_cop_came(int from, const uint8_t *m, size_t n)
{
    LanCopSays &says = g_cop.says[from];
    if (n != sizeof says) return;
    memcpy(&says, m, n);
    if (g_lan.state != LAN_DRIVES || lan_me().finish || !lan_cars_gone()) return;
    if (lan_we_are_the_cop()) {
        g_cop.clock.said(says.seconds, says.lights & 8, lan_race_ms());
        if (manager()) share_the_damage(from);
        return;
    }
    if (says.arrested >> g_lan.told.slot & 1) {
        fprintf(stderr, "lan: we are arrested\n");
        lan_we_are_out(kArrested, FINISH_ARRESTED);
    } else if (says.chases != g_cop.after[from] && says.chases == g_lan.told.slot) lan_news(lan_racer_name(from) + "\x03" "is after you");
    g_cop.after[from] = says.chases;
}

void lan_cop_lets_go(u32 car)
{
    const auto quiet = [] { if (const u32 ours = pc_player_car()) SW(ours + kLights, 0), SW(ours + kSiren, 0); };
    if (const u32 pullover = manager() ? pullover_of(car) : 0; pullover && LW(pullover + 12)) {     // we were arresting it: it got home, left, or the other was first
        if (const u32 ours = pc_player_car(); ours && LW(pullover + 24)) pc_call(0x228f00, LW(ours + 24));       // Player::StopBustedDisplay
        for (const u32 at : {12, 20, 24}) SW(pullover + at, 0);
        quiet();
    }
    const u32 number = manager() ? LW(manager() + 12) : 7, cop = number < 7 ? LW(manager() + 16 + 4 * number) : 0, pursuit = cop ? LW(cop) : 0;
    if (!pursuit || LW(pursuit + 16) != car) return;                                        // (tPursuit +16: whom it is after)
    pc_call(0x224560, manager(), pursuit);                                                  // DeletePursuit
    SW(cop, 0);
    quiet();
}
// The game ends the race with the arrest that makes as many as there are racers: it is asked with our own next one
void lan_cop_arrest_by_the_other()
{
    if (manager() && g_lan.state == LAN_DRIVES) SW(manager() + kArrests, LW(manager() + kArrests) + 1);
}

// Race: +24 how many racers, +1572 their RacingCars. The police's go behind the last and are not counted: the places, the HUD and the results are the
// racers' own then. A cop's own game has its own cop among them, as the game's Be the Cop does, but not the other one
void lan_no_racers(u32 race)
{
    for (int s = 0; s < kLanSeats; s++) {
        const u32 car = lan_is_cop(s) && s != g_lan.told.slot ? lan_car(s) : 0, n = race ? LW(race + 24) : 0, its = car ? LW(car + 28) : 0;
        if (!its || n < 2 || n > 8) continue;
        u32 at = 0;
        while (at < n && LW(race + 1572 + 4 * at) != its) at++;
        if (at == n) continue;                  // it is out already
        for (; at + 1 < n; at++) SW(race + 1572 + 4 * at, LW(race + 1572 + 4 * (at + 1)));
        SW(race + 1572 + 4 * (n - 1), its);
        SW(race + 24, n - 1), SW(kParameters + 52, LW(kParameters + 52) - 1);
        fprintf(stderr, "lan: slot %d is the police and no racer: %u in the race's list\n", s, n - 1);
    }
}

// ---- the game's own functions --------------------------------------------------------------------------------------------------------------------------
// tCopManager::CreatePullover plays a scene for the last car, which only the police's player would see: every arrest is as the others are here, the word
// on the screen and the race goes on. In a race with police it is ours alone, and plays; but there must be somebody to write the ticket
void HOOK_CreatePullover__11tCopManagerP8tPursuitP3Carb(Ctx &c, void (*orig)(Ctx &))
{
    if (lan_police() && c.r[7].w[0]) {
        g_pc_ctx = &c;
        if (!lan_police_officer(c.r[4].w[0], c.r[5].w[0])) c.r[7].d[0] = 0;
    }
    if (!lan_we_are_the_cop()) return orig(c);
    const u32 self = c.r[4].w[0], made = LW(self + kArrests);
    SW(self + kArrests, (u32)-100);
    orig(c);
    SW(self + kArrests, made);
}
// The game names the car by its number in the world (Car +8), not by its driver's. The others are told before the game goes on: with the last arrest it
// ends our race, and who is arrested would hear of that first
void HOOK_EndPullover__11tCopManageri(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], number = c.r[5].w[0];
    int slot = -1;
    if (lan_we_are_the_cop() && number < 8 && LW(self + kPullovers + 28 * number + 20))
        for (int s = 0; s < kLanSeats; s++) if (const u32 car = s != g_lan.told.slot && !g_lan.racers[s].finish ? lan_car(s) : 0; car && LH(car + 8) == number) slot = s;
    if (slot < 0) return orig(c);
    g_pc_ctx = &c;
    LanRacer &p = g_lan.racers[slot];
    p.finish = kArrested;
    say_how_it_goes(pc_player_car());
    if (p.bot) lan_bot_arrested(slot);
    orig(c);
    g_pc_ctx = &c;
    p.gone = true;
    lan_cop_lets_go(lan_car(slot));             // (the horn may have named it again while it was being arrested)
    lan_cars_out(slot);
    fprintf(stderr, "lan: slot %d is arrested\n", slot);
    lan_news(lan_racer_name(slot) + "\x03" "is arrested");
}
// tCopManager::CreateCop puts the police's player at the place the track has for that, two of them at one and the same: the second begins behind the first
void HOOK_CreateCop__11tCopManagerP10DriverInfob(Ctx &c, void (*orig)(Ctx &))
{
    const u32 places = c.r[4].w[0] + kPlaces;
    if (!c.r[6].w[0] || !lan_we_are_the_cop() || !(g_lan.told.police & ((1u << g_lan.told.slot) - 1))) return orig(c);
    std::vector<u32> were;
    for (u32 i = 0, n = std::min<u32>(LW(places), 64); i < n; i++) {                        // (the car looks the other way than the road goes)
        const u32 at = places + 4 + 28 * i;
        const float way = LH(at + 12) * 6.2831853f / 65536;
        were.push_back(LW(at + 4)), were.push_back(LW(at + 8));
        sf(at + 4, lf(at + 4) + kBetweenCops * std::cos(way)), sf(at + 8, lf(at + 8) + kBetweenCops * std::sin(way));
    }
    orig(c);
    for (u32 i = 0; i < were.size(); i += 2) SW(places + 4 + 14 * i + 4, were[i]), SW(places + 4 + 14 * i + 8, were[i + 1]);
    if (const u32 ours = pc_player_car()) fprintf(stderr, "lan: the second cop begins at %.0f %.0f\n", lf(ours + 96), lf(ours + 100));
}
// tPlayerCop::SelectCarToChase looks among all the racing cars of the world, and passes over those that have finished: so does the other cop's
void HOOK_SelectCarToChase__10tPlayerCop(Ctx &c, void (*orig)(Ctx &))
{
    const int other = lan_we_are_the_cop() ? the_other_cop() : -1;
    const u32 car = other >= 0 ? lan_car(other) : 0, its = car ? LW(car + 28) : 0;
    if (!its) return orig(c);
    const u16 was = LH(its + 18);
    SH(its + 18, FINISH_NORMAL);
    orig(c);
    SH(its + 18, was);
}
// Car::DamageCap draws the triangle over every car that the police's player is to stop. The other cop is none of them
void HOOK_DamageCap__3Carbff(Ctx &c, void (*orig)(Ctx &))
{
    const int slot = lan_we_are_the_cop() ? lan_slot_of_car(c.r[4].w[0]) : -1;
    if (slot < 0 || !lan_is_cop(slot)) orig(c);
}
// tCopManager::MonitorImpact counts each blow to the car that is chased, while its cop is near. When both chase it, both games see every blow: it is the
// nearer one's
void HOOK_MonitorImpact__11tCopManagerP3Carfb(Ctx &c, void (*orig)(Ctx &))
{
    const int other = lan_we_are_the_cop() ? the_other_cop() : -1;
    const u32 hit = c.r[5].w[0], theirs = other >= 0 ? lan_car(other) : 0, ours = theirs ? pc_player_car() : 0;
    if (ours && hit && g_cop.says[other].chases >= 0 && g_cop.says[other].chases == lan_slot_of_car(hit)) {
        const auto far = [hit](u32 car) { return std::hypot(lf(car + 96) - lf(hit + 96), lf(car + 100) - lf(hit + 100)); };
        if (far(theirs) < far(ours)) return;
    }
    orig(c);
}
// AICarController's pull over: the controller of a car that we only move is a smaller thing, and has no room for it
void HOOK_retail_1908d8(Ctx &c, void (*orig)(Ctx &))
{
    const u32 car = lan_race() ? LW(c.r[4].w[0]) : 0;
    if (!car || LW(car + 32) == 2) orig(c);
}
