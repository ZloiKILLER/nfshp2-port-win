// What a race with others does not have, or has as its host says: nothing that stops or slows one player's world alone, or shows it another picture than
// the road; the same car handling, damage and boost for all where the host has set them. The rows of the pause menu that do nothing are grey.
#include <cstdio>
#include <cstring>

#include "hw.h"
#include "lan_cars.h"
#include "lan_hub.h"
#include "lan_race.h"
#include "pcconfig.h"
#include "pcmenu.h"
#include "race_mods.h"

namespace {
const u32 kProfile = 0x2fc050 + 0x10738;                // the first player's options in the FrontendDatabase
const u32 kHandling = kProfile + 1606, kGears = kProfile + 1607;
const float kBoostRestS = 6;                            // the host's Speed Boost is the game's own 4 s, and then this long none
u32 gp() { return g_pc_ctx->r[28].w[0]; }

void no(Ctx &c) { c.r[2].d[0] = 0; }
void no_in_a_race(Ctx &c, void (*orig)(Ctx &)) { lan_race() ? no(c) : orig(c); }

void grey(u32 screen, u32 row) { pc_call(0x16d198, row, 0, screen); }           // GrayMenuItem
void grey(u32 screen, u32 row, u32 value)               // and its value away, as the game does with Damage on its demo disc
{
    grey(screen, row);
    pc_call(0x144968, screen, value, 0);                // FlailerSetVisibility
}
const u32 kRow = 0x52e039f2;                            // the hash of MENUITEM_0; the others follow
}   // namespace

// ---- the player's options ------------------------------------------------------------------------------------------------------------------------------
// StartRace copies them from the profile into the race, and GetOptionsSetFromRace back as it ends, so that what was changed in the pause menu stays.
// What is not the player's choice (the gears of the lobby's Car settings, the host's handling) is lent for the copy and kept from the way back
static struct { bool gears, handling; u8 own; } g_lent;
void lan_lend_options(bool ours)
{
    g_lent = {ours, ours && lan_mod(OPT_HANDLING), LB(kHandling)};
    if (g_lent.gears) SB(kGears, (u8)(g_cfg.online_gears >= 0 && g_cfg.online_gears <= 2 ? g_cfg.online_gears : 0));     // (given back: pcsettings.cpp)
    if (g_lent.handling) SB(kHandling, lan_mod(OPT_EXTREME));
}
void lan_options_back() { if (g_lent.handling) SB(kHandling, g_lent.own); }
bool lan_own_extreme() { return LB(kHandling) == 1; }
void lan_own_extreme(bool on) { SB(kHandling, on); }
void HOOK_GetOptionsSetFromRace__16FrontendDatabase(Ctx &c, void (*orig)(Ctx &))
{
    const u8 gears = LB(kGears), handling = LB(kHandling);
    orig(c);
    if (g_lent.gears) SB(kGears, gears);
    if (g_lent.handling) SB(kHandling, handling);
}

// ---- driving -------------------------------------------------------------------------------------------------------------------------------------------
// Collisions Off: two bodies that may touch (the witness's, +96 and +100) are not looked at when both are players' cars
static bool of_a_player(u32 body)
{
    for (int s = 0; body && s < kLanSeats; s++)
        if (const u32 car = lan_car(s); car && LW(car + 52) == body) return true;
    return false;
}
void HOOK_TestForContact__20CollisionBodyWitnessPt6bTList1Z7Contact(Ctx &c, void (*orig)(Ctx &))
{
    const u32 witness = c.r[4].w[0];
    if (!lan_mod(OPT_GHOSTS) || !of_a_player(LW(witness + 96)) || !of_a_player(LW(witness + 100))) orig(c);
}

void HOOK_IsJumpCamAvailable__6Player(Ctx &c, void (*orig)(Ctx &)) { no_in_a_race(c, orig); }
void HOOK_NitroAvailable__10RealDriver(Ctx &c, void (*orig)(Ctx &))
{
    if (!lan_race()) return orig(c);
    if (!lan_boost()) return no(c);
    const u32 rest = gp() - 22444, was = LW(rest);      // NitrousRechargeTime, nought in the game
    u32 word;
    memcpy(&word, &kBoostRestS, 4);
    SW(rest, word);
    orig(c);
    SW(rest, was);
}

// ---- the race's flow -----------------------------------------------------------------------------------------------------------------------------------
enum { RC_PAUSED = 6 };                                 // the RaceCoordinator's states; 4, 5 and 9 are replays
// To a replay, View Replay's in the pause menu among them: out of the pause instead, to what was before it, or nowhere
bool lan_flow(u32 flow, u32 &to)
{
    if (!lan_race() || !flow || !(to == 4 || to == 5 || to == 9)) return true;
    to = LW(flow + 24);
    return LW(flow) == RC_PAUSED;
}
bool lan_paused()
{
    const u32 flow = g_pc_ctx ? LW(gp() - 22216) : 0;
    return flow && LW(flow) == RC_PAUSED;
}
// The pause menu is up over a race that goes on, as it does for the others: the game's main loop makes no step of the world while this is so. Our car's
// controls are let go as the menu comes, so it rolls on
void HOOK_IsGameFlowPaused__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (lan_between(LAN_DRIVES, LAN_FINISHED) && lan_cars_gone()) no(c);
    else orig(c);
}
static bool in_the_race() { return lan_race() && pc_racing(); }
void HOOK_MaybeRestart__9PauseMenu(Ctx &c, void (*orig)(Ctx &)) { in_the_race() ? no(c) : orig(c); }
void HOOK_SeeRestartRace__11EndGameMenu(Ctx &c, void (*orig)(Ctx &)) { in_the_race() ? no(c) : orig(c); }
void HOOK_SeeViewReplay__11EndGameMenu(Ctx &c, void (*orig)(Ctx &)) { no_in_a_race(c, orig); }
void HOOK_SetRaceStage__4Race10eRaceStage(Ctx &c, void (*orig)(Ctx &))
{
    if (lan_between(LAN_LOADED, LAN_ALONE)) fprintf(stderr, "lan: the race's stage %u, %.0f ms after the start\n", c.r[5].w[0], lan_cars_gone() ? lan_race_ms() : 0.0f);
    orig(c);
}

// ---- the pause menu ------------------------------------------------------------------------------------------------------------------------------------
void lan_pause_menu(u32 screen)
{
    if (!lan_race()) return;
    grey(screen, kRow + 2);                             // Restart Race
    grey(screen, kRow + 4);                             // View Replay
}
// its Options (+96 the screen): no Jump and Zone cameras, and Damage and the Driving Style are everybody's
void HOOK_PauseOptionsCameraRows(Ctx &c, void (*orig)(Ctx &))
{
    const u32 page = c.r[4].w[0];
    orig(c);
    if (!lan_race() || !page) return;
    g_pc_ctx = &c;
    grey(LW(page + 96), kRow + 7, 0x1f1b628b);
    grey(LW(page + 96), kRow + 8, 0x16e95f2b);
}
void HOOK___12PauseOptionsi12JoystickPort(Ctx &c, void (*orig)(Ctx &))
{
    const u32 page = c.r[4].w[0];
    orig(c);
    if (!lan_race() || !page) return;
    g_pc_ctx = &c;
    grey(LW(page + 96), kRow + 4, 0xb6791614);
    if (g_lent.handling) grey(LW(page + 96), kRow + 5, 0xa2450f0f);
}
void HOOK_SetDrivingStyle__12PauseOptions13ScreenMessage(Ctx &c, void (*orig)(Ctx &))
{
    lan_race() && g_lent.handling ? no(c) : orig(c);
}
