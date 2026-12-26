// Options > Extras > Any Lap Count (lap_count.cpp): what the race start's hook (traffic.cpp) calls of it.
#pragma once
#include "ps2.h"

// FrontendDatabase::StartRace, before the game's own: the lap count a point-to-point race's record goes by
void lap_count_start();
