// Small things that the game's own fixes and the frame ask of each other.
#pragma once
#include "game/game.h"

extern u32 g_frame_no;                                  // display_frame.cpp: frames of the game's so far
static const u32 kDrawTableOff = 192u << 20;            // ps2.h's list: the port's own memory past the heap's second part starts here

void fixes_before_frame(Ctx &c);                        // game_fixes.cpp: the race's rate, Object Detail for cars, the speed log, the limits' log
// While it lives and `wanted`, cars choose their models by their size, as the PS2 has it, whatever Object Detail says.
class CarDetailBySize {
public:
    explicit CarDetailBySize(bool wanted);
    ~CarDetailBySize();
    CarDetailBySize(const CarDetailBySize &) = delete;
    CarDetailBySize &operator=(const CarDetailBySize &) = delete;

private:
    bool on_;
    u32 drivers_ = 0, car_ = 0, tire_ = 0;
};
