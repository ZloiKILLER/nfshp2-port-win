// A race at 60 steps a second counted in the PS2's steps of a thirtieth of a second (steps60.cpp has what goes by it and why).
#pragma once
#include "game/game.h"

namespace game {

// One pass of the game's loop, or one step of the world, against the PS2's.
struct Ps2Step {
    bool on = false;                    // the race runs at 60: false at 30 and in the attract demo, where a step is a PS2's step
    bool opens = true, closes = true;   // a PS2's step begins with it, ends with it: both when it is a whole one
    float part = 1.0f;                  // how much of a PS2's step it is: 0.5 or 1

    bool first_half() const { return on && !closes; }
    bool second_half() const { return on && !opens; }
    bool half() const { return on && opens != closes; }
};

const Ps2Step &world_step();            // the step the world is making
const Ps2Step &loop_step();             // the pass of the main loop, the pause's too: what the sounds go by
s64 ps2_steps();                        // the PS2's steps the world has begun, less one: WorldLoopCounter as the PS2 would have it
s64 ps2_steps_before();                 // the same at the step before: equal in a second half

// While it lives at 60, WorldLoopCounter is what the PS2's would be when the check behind it is due, and a number that no check waits
// for otherwise: "every 8th loop" is every 8th of the PS2's.
class PeriodicChecks {
public:
    PeriodicChecks(const Ctx &c, bool due);
    ~PeriodicChecks();
    PeriodicChecks(const PeriodicChecks &) = delete;
    PeriodicChecks &operator=(const PeriodicChecks &) = delete;

private:
    u32 at_, was_;
};

} // namespace game
