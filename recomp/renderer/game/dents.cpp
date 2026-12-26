// Dents on every car. On the PS2 only the player's body bends where it was hit; the rivals and the police have the same damage, sector by
// sector, and show it by scratches alone. A bent body needs vertices of its own, and there was no memory for eight.
//
// With Level of Detail at Maximum every racer and policeman has them. The game's own code does it all, for any car whose DriverInfo says so:
// it makes the second and next car of one model a copy of the body, bends it and mends it. The copies lie past the PS2's 32 MB (HeapFar,
// pcheap.h). The traffic has no damage of its own in the game and stays whole.
//
// The third body, for a car far away, is one for all cars of a model: bent for one, it would be bent for its neighbours. The player's is
// left as the game has it; nobody else's is touched.
#include "pcheap.h"

#include "game/race_rules.h"

namespace game {

void dents_for_all()
{
    constexpr u32 kType = 0, kBends = 7;                            // RideInfo::Type, CanBeVertexDamaged
    constexpr u32 kTypeSize = 1376, kUsage = 1336, kTraffic = 2;    // CarTypeInfo::UsageType
    const u32 params = var::TheRaceParameters, types = LW(var::CarTypeInfoArray), drivers = LW(params + kRaceDrivers);
    if (!types) return;
    for (u32 n = 0; n < drivers && n < 64; ++n) {
        const u32 driver = call(fn::GetDriverInfo, {params, n});
        if (!driver) continue;
        const s32 type = static_cast<s32>(LW(driver + kDriverRide + kType));
        if (type >= 0 && LW(types + static_cast<u32>(type) * kTypeSize + kUsage) != kTraffic) SB(driver + kDriverRide + kBends, 1);
    }
}

} // namespace game

using namespace game;

void HOOK_eDuplicateSolid__FPCcT0(Ctx &c, void (*orig)(Ctx &))
{
    const HeapFar far(race_rules().dents);
    orig(c);
}

void HOOK_AddModel__10BodyDamageP6eModelPCci(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kOfCarDamage = 8;                                 // CarDamage::TheBodyDamage; its first word is the car
    const u32 name = c.r[6].w[0];
    if (race_rules().dents && name) {
        const u32 car = LW(c.r[4].w[0] - kOfCarDamage), type = driver_type(car);
        const char *const text = reinterpret_cast<const char *>(host(name));
        const size_t length = strlen(text);
        if (type && type != kDriverPlayer && length > 2 && !strcmp(text + length - 2, "_C")) return;
    }
    orig(c);
}
