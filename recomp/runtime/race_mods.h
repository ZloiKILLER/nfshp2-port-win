// What the host of a LAN race sets for everybody in it: the page Extras, and Damage, Traffic and Police of the race's own settings. A word of bits that goes
// with the lobby and with the race's start (LanRules; lan_race.cpp,
// lan_cars.cpp and lan_rules.cpp do it), and beside it the filter's number.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "photo_filters.h"

const uint32_t OPT_POLICE = 1u << 2;            // police cars, where that is the host's to say (lan_free_police)
const uint32_t OPT_TRAFFIC = 1u << 3;           // the game's six cars, the same for everybody (lan_traffic.h)
const uint32_t OPT_BOOST = 1u << 12;            // Speed Boost for all: 4 s of it, then 6 s of waiting
const uint32_t OPT_EXTREME = 1u << 13;          // with OPT_HANDLING: Extreme handling for all, else Classic
const uint32_t OPT_GHOSTS = 1u << 14;           // the players' cars go through each other
const uint32_t OPT_HANDLING = 1u << 25;         // the host sets the handling; without it each player drives with their own
const uint32_t OPT_DAMAGE = 1u << 26;
const uint32_t OPT_CARS = 1u << 27;             // Extras > Extra Cars & Liveries: may be chosen
const uint32_t OPT_EFFECT_SHIFT = 28, OPT_EFFECT = 15u << OPT_EFFECT_SHIFT;      // one of kModEffects, 0 none
const uint32_t kPageMods = OPT_BOOST | OPT_EXTREME | OPT_GHOSTS | OPT_HANDLING | OPT_CARS | OPT_EFFECT;       // the page Extras, with the filter
const uint32_t kLanMods = kPageMods | OPT_DAMAGE | OPT_TRAFFIC | OPT_POLICE;

// The game's own easter eggs (its cheats' names), in the order of the bits, and after them Photo Mode's effects: photo is what draws one (photomode.cpp,
// pc_photo_own_effect; -1: the chrome that keeps the paint)
struct ModEffect { const char *name; int photo; };
const ModEffect kModEffects[] = {{"None", 0}, {"Motion Blur", 0}, {"Black & White", 0}, {"Heavy Fog", 0}, {"R/C Car", 0}, {"Video Mode", 0}, {"Chrome Cars", 0},
                                 {"Chrome Paint", -1}, {"Film Grain", 1}, {"Letterbox", 2}, {"Aberration", 3}, {"VHS", 4}, {"Light Leak", 6}};
const uint32_t kModEffectCount = sizeof kModEffects / sizeof *kModEffects;

inline uint32_t mods_effect(uint32_t o) { return (o & OPT_EFFECT) >> OPT_EFFECT_SHIFT; }
// of any word: what there is of the LAN's
inline uint32_t lan_mods(uint32_t o)
{
    o &= kLanMods;
    if (!(o & OPT_HANDLING)) o &= ~OPT_EXTREME;
    if (mods_effect(o) >= kModEffectCount) o &= ~OPT_EFFECT;
    return o;
}
// the filter by its place in Photo Mode's list; 0 none
inline int lan_filter(int f) { return f > 0 && f < kPhotoFilterCount ? f : 0; }
// a car of Extras > Extra Cars & Liveries: "t64", "t65s0" (car_table.h: the types after the disc's 64)
inline bool extra_car(const std::string &car) { return car.size() > 2 && car[0] == 't' && atoi(car.c_str() + 1) >= 64; }

// what of the page Extras is on, in words, for a row of a page: as many as fit into `most` letters, then how many more ("Extra cars, Sepia filter +2")
inline std::string mods_words(uint32_t o, int filter, size_t most = 200)
{
    o = lan_mods(o);
    std::vector<std::string> on;
    if (o & OPT_CARS) on.push_back("extra cars");
    if (o & OPT_BOOST) on.push_back("Speed Boost");
    if (o & OPT_HANDLING) on.push_back(o & OPT_EXTREME ? "Extreme handling" : "Classic handling");
    if (o & OPT_GHOSTS) on.push_back("no collisions");
    if (mods_effect(o)) on.push_back(kModEffects[mods_effect(o)].name);
    if (lan_filter(filter)) on.push_back(std::string(kPhotoFilters[filter].name) + " filter");
    if (on.empty()) return "None";
    on[0][0] = (char)toupper((unsigned char)on[0][0]);
    std::string s;
    for (size_t n = on.size(); n > 0; n--) {
        s = on[0];
        for (size_t i = 1; i < n; i++) s += ", " + on[i];
        if (n < on.size()) s += " +" + std::to_string(on.size() - n);
        if (s.size() <= most) break;
    }
    return s;
}
