// What a race is loaded with of the port's own rules (race_rules.cpp): settled when its track begins to load, so that a replay of it, which
// is the race driven once more, goes by the same ones whatever is switched on the way.
#pragma once
#include "game/game.h"

namespace game {

struct RaceRules {
    bool demo = false;          // a recording of the PS2 from the disc: everything in it stays as it was there
    bool dents = false;         // every racer's and policeman's body bends (dents.cpp)
};
const RaceRules &race_rules();

// Offsets in the game's structures that more than one of these files goes by.
inline constexpr u32 kRaceDemo = 28, kRacePlayers = 48, kRaceTicketsToArrest = 636, kRaceDrivers = 776;            // RaceParameters
inline constexpr u32 kDriverType = 8, kDriverRide = 12;                                                             // DriverInfo
inline constexpr u32 kDriverPlayer = 1, kDriverTraffic = 3;
inline constexpr u32 kCarDriver = 20, kCarPlayer = 24, kCarSpeed = 964, kCarSound = 2132;                          // Car

inline bool in_demo() { return LW(var::TheRaceParameters + kRaceDemo) != 0; }
inline bool in_race() { return LW(var::CurrentGameFlowState) == 6; }
inline u32 driver_type(u32 car)
{
    const u32 driver = car ? LW(car + kCarDriver) : 0;
    return driver ? LW(driver + kDriverType) : 0;
}

} // namespace game
