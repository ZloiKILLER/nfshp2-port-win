// What is settled as a race's track begins to load: which of the port's own rules it has, and three mistakes of the PS2's game mended there.
//
// The glass and lamps of the BMW M5 and Z8. Every body has fifteen things that break: lamps, mirrors, windows, the bonnet. The M5 and the Z8,
// and the police's M5, had some of them forbidden by a table in the program; the models have the broken glass all the same, and the pieces.
//
// Where the pieces of a broken thing fly from. A broken lamp, mirror or window throws a handful of pieces from a place on the body, and with
// it goes a part of the car's speed. Of the fifteen records of it the lamps' and mirrors' have neither the place nor the speed, so that they
// all fell in one spot under the middle of the car; the rear and three side windows' have the speed but not the place; and the left
// headlight's blank glass is of the right one's group. Three records are whole (the radiator, the left front window, the bonnet): the rest
// are made after them. The pictures and the numbers of pieces are the game's.
//
// The film of an arrest. The game loads the one it has chosen for the arrest and then plays the one by the number of the last ticket's,
// which is not in memory more often than not.
//
// In the demos on the disc, recordings of the PS2, all of it is as it was there.
#include "game/alpha_cameras.h"
#include "lan.h"
#include "game/race_rules.h"

#include <algorithm>

namespace game {
namespace {

RaceRules g_rules;

// ---- what breaks on the BMWs: three pairs of a car's name and the bits of what does not
constexpr u32 kNever = 0x3ff0000, kNeverFirst = 4, kNeverStep = 8, kNeverCount = 3;

void glass_breaks(bool all)
{
    for (u32 i = 0; i < kNeverCount; ++i) SW(var::UnbreakableCarDamageItemTable + kNeverFirst + i * kNeverStep, all ? 0 : kNever);
}

// ---- the pieces: AcidEmitterData
constexpr u32 kName = 8, kGroup = 16, kWithTheCar = 80, kPlaceOnCar = 88;
constexpr float kShare = 0.6f;          // of the car's speed, as the whole records have it
struct Pieces {
    u32 name;
    s32 place;                          // CarPosition
    float share;                        // the game's own MotionInherit
    u32 group = 0, games_group = 0;
};
constexpr Pieces kPieces[] = {
    {0xa9844dbd, 20, 0, 0xacdf6e4a, 0x493bff1d},        // Headlight_LEFT_BLANK
    {0x63a0b4b1, 21, 0},                                // Headlight_RIGHT
    {0x5b7a0150, 22, 0}, {0x50ad0043, 23, 0},           // BrakeLight_LEFT, _RIGHT
    {0x8ef1694e, 24, 0}, {0xf3116801, 25, 0},           // Mirror_LEFT, _RIGHT
    {0x1dd6aec5, 13, kShare},                           // WindowRear
    {0x26af3886, 15, kShare},                           // Window_LEFT_REAR
    {0xa59dbc38, 16, kShare}, {0xa3c9c6b9, 17, kShare}, // Window_RIGHT_FRONT, _RIGHT_REAR
};

void pieces_fly(bool from_their_places)
{
    int left = 4096;
    for (u32 data = LW(var::EmitterDataList); data && data != var::EmitterDataList && left > 0; data = LW(data), --left)
        for (const Pieces &p : kPieces) {
            if (LW(data + kName) != p.name) continue;
            write_float(data + kWithTheCar, from_their_places ? kShare : p.share);
            SW(data + kPlaceOnCar, from_their_places ? static_cast<u32>(p.place) : 0);
            if (p.group) SW(data + kGroup, from_their_places ? p.group : p.games_group);
        }
}

} // namespace

const RaceRules &race_rules() { return g_rules; }

void dents_for_all();                   // dents.cpp

} // namespace game

using namespace game;

void HOOK_GameFlowLoadingTrackCommonPart1__Fi(Ctx &c, void (*orig)(Ctx &))
{
    g_rules.demo = in_demo();
    g_rules.dents = g_cfg.max_detail && !g_rules.demo;
    glass_breaks(!g_rules.demo);
    pieces_fly(!g_rules.demo);
    if (g_rules.dents) dents_for_all();
    if (g_cfg.alpha_cameras && !lan_race() && !g_rules.demo && LW(var::TheRaceParameters + kRacePlayers) == 1) driver_clips_ready();
    orig(c);
}

void HOOK_PlayNextNis__6PlayerP3CarT1PFi_vi(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kArrestFilm = 232, kTicketFilm = 236;                     // Player::ArrestNisIndex, TicketNisIndex
    const u32 player = c.r[4].w[0], car = c.r[5].w[0], params = var::TheRaceParameters, police = LW(var::pCopManager);
    const bool arrest = player && car && police && !in_demo() && !call(fn::IsFreeRun, {params}) &&
                        static_cast<s32>(call(fn::GetNumTickets, {police, car})) >= static_cast<s32>(LW(params + kRaceTicketsToArrest));
    if (!arrest) return orig(c);
    const s32 ticket = static_cast<s32>(LW(player + kTicketFilm)), film = static_cast<s32>(LW(player + kArrestFilm));
    SW(player + kTicketFilm, static_cast<u32>(std::max(film, 0)));
    orig(c);
    SW(player + kTicketFilm, static_cast<u32>(std::max(ticket, 0)));
}
