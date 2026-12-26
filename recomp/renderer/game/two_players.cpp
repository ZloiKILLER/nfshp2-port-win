// The split screen shows what a single player's picture does: here is what the game left out of it besides the size of a car (AsForOnePlayer
// in scene.h does that one).
#include <array>
#include <cmath>

#include "game/scene.h"

namespace game {
namespace {

// A rocket of the helicopter that goes off by a player's car blinds that player for a moment. The game has one such flash for the whole
// screen, so with two players there was none. Each has an own one here: the game's flash is lent to the view that is drawn.
struct Flash {
    u32 begins = 0, since = 0, phase = 0;
};
std::array<Flash, 2> g_flashes;

constexpr u32 kPlayerCar = 4;                           // Player::MyCar
constexpr u32 kMovement = 36, kPlace = 96;              // Car: TheMovementMode, 0: it is not there; its position
constexpr u32 kMethods = 80, kGetPosition = 24;         // DynamicCollisionBody; a method: what to add to `this`, a number, the function
constexpr u32 kReach = 20;                              // ExplodeParams::MaxRange, metres along the ground
constexpr u32 kRocket = 1;                              // MunitionsType

void blind_who_is_near(u32 rocket, u32 warhead)
{
    const u32 method = LW(rocket + kMethods) + kGetPosition;
    const core::Vec3 at = read_vec3(call(LW(method + 4), {rocket + static_cast<u32>(static_cast<s32>(static_cast<s16>(LH(method))))}));
    for (u32 n = 0; n < g_flashes.size(); ++n) {
        const u32 player = LW(var::pPlayersByIndex + n * 4), car = player ? LW(player + kPlayerCar) : 0;
        if (!car || !LW(car + kMovement)) continue;
        const core::Vec3 away = read_vec3(car + kPlace) - at;
        if (std::hypot(away.x, away.y) < read_float(warhead + kReach)) g_flashes[n].begins = 1;
    }
}

void flash_of(u32 view, Flash &f)
{
    SW(var::bStartGlare, f.begins), SW(var::GlareStartTimer, f.since), SW(var::iGlarePhase, f.phase);
    call(fn::StuffSunGlare, {view});
    f = {LW(var::bStartGlare), LW(var::GlareStartTimer), LW(var::iGlarePhase)};
    SW(var::bStartGlare, 0), SW(var::GlareStartTimer, 0);
}

} // namespace
} // namespace game

using namespace game;

void HOOK_ExplodeWarhead__8MunitionP13ExplodeParams13MunitionsType(Ctx &c, void (*orig)(Ctx &))
{
    if (c.r[6].w[0] == kRocket && pc_two_player_race()) blind_who_is_near(c.r[4].w[0], c.r[5].w[0]);
    orig(c);
}

// The sun itself is the renderer's; the flash of a rocket, which the game draws with it, is squares over the view.
void HOOK_StuffSun__FP5eView(Ctx &c, void (*)(Ctx &))
{
    const u32 view = c.r[4].w[0];
    if (!view) return;
    const u32 id = LW(view);
    if (!pc_two_player_race()) {
        g_flashes = {};
        call(fn::StuffSunGlare, {view});
    } else if (id == 1 || id == 2) {
        if (LW(var::bResetGlare)) g_flashes = {}, SW(var::bResetGlare, 0);              // the game puts it out: a restart, a car put back on the road
        flash_of(view, g_flashes[id - 1]);
    }
}

// Changing gear and idling: a driver in a closed car does neither while the game draws a second view, the other player's or the mirror's on
// the screen. The first is as one player's picture here, and the mirror's view that is there for the car's own mirrors alone is none either:
// with it no driver changed gear any more.
void HOOK_IsThisAnimationBlackballed__F19DriverAnimationType7CarTypeP13CharacterInfo(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kOne = 1, kWithMirror = 2, kSplit = 3;                                // EVIEWMODE
    constexpr u32 kMirrorOnScreen = 212;                                                // Player: what moves the camera of the mirror it sees
    const u32 mode = LW(var::CurrentViewMode), player = LW(var::pPlayersByIndex);
    const bool one = mode == kSplit || (mode == kWithMirror && !(player && LW(player + kMirrorOnScreen)));
    if (one) SW(var::CurrentViewMode, kOne);
    orig(c);
    if (one) SW(var::CurrentViewMode, mode);
}
