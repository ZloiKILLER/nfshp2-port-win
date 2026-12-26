// Extras, Headlights Always On (lamps_on.cpp).
#pragma once
#include "game/game.h"

namespace game {

// While one lives, the car of that CarRenderInfo is drawn with its lamps lit. For a race's cars.
class LitLamps {
public:
    LitLamps(Ctx &c, u32 info);
    ~LitLamps();
    LitLamps(const LitLamps &) = delete;
    LitLamps &operator=(const LitLamps &) = delete;

private:
    u32 time_of_day_ = 0;               // where it is changed, 0: nowhere
    u16 was_ = 0;
    float was_rear_ = 0;
};

float lamp_glow(u32 lamp, float strength);      // how strong a lamp's glow is, by its name and the game's own answer; 0: none

} // namespace game
