// How the player sees who is who in a LAN race: the marks on the minimap, and the arrows at the bottom for the cars close behind. To the game the others are the
// computer's racers, all of one colour. Here the police is blue whoever plays it, and another player has the colour of the second one, both as in the
// game's own races for two; the computer's racers, and the cars whose players have left, are as the game has them.
#include "hw.h"
#include "lan.h"
#include "lan_cars.h"
#include "lan_race.h"
#include "pcmenu.h"

namespace {
enum { PLAYER_2 = 1, COP_PLAYER = 2 };          // TrackMapMarkerTypes
const u32 kMarkColours = 0x3143a8;              // TrackMapMarkerInfo: red, green and blue of each
const u32 kWorld = 22120;                       // below gp, pCurrentWorld: +32 the first of the computer's racers, +36 the first after them, +44 the cars
const u32 kArrows = 1112;                       // Player::pFlailerTracker, seven: the computer's racers in their order, then its police
const u32 kPoliceArrow = 0xff800000;            // as Player::RenderHud has it for them
} // namespace

int lan_map_mark(u32 car)
{
    const int slot = lan_race() ? lan_slot_of_car(car) : -1;
    if (slot < 0 || slot == g_lan.told.slot) return -1;
    if (lan_is_cop(slot)) return COP_PLAYER;
    const LanRacer &r = g_lan.racers[slot];
    return r.bot || r.left ? -1 : PLAYER_2;
}

void lan_arrows(u32 player)
{
    const u32 world = lan_race() ? LW(g_pc_ctx->r[28].w[0] - kWorld) : 0;
    if (!world) return;
    const u32 first = LW(world + 32), racers = LW(world + 36) - first;
    for (u32 i = 0; i < 7 && i < racers; i++) {
        const int mark = lan_map_mark(LW(world + 44 + 4 * (first + i)));
        const u32 arrow = LW(player + kArrows + 4 * i), theirs = kMarkColours + 3 * PLAYER_2;
        if (mark < 0 || !arrow) continue;
        pc_call(0x141288, arrow, mark == COP_PLAYER ? kPoliceArrow : 0xff000000 | LB(theirs + 2) << 16 | LB(theirs + 1) << 8 | LB(theirs));     // FlailerBitmapChunk::SetColor
    }
}
