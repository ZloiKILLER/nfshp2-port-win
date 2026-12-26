// Options > Extras > More Challenge Modes (challenge_modes.cpp): what the places of the program that other files have the hooks of call.
#pragma once
#include "ps2.h"

// FrontendDatabase::StartRace, before the game's own (traffic.cpp's hook): the race becomes the mode's
void challenge_modes_start(Ctx &c);
// IsTrackUnavailable, after the game's own (traffic.cpp's hook): whether the mode has no use for the track
bool challenge_modes_no_track(Ctx &c, int track);
