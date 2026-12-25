// The game fogs by a table of 256 steps over its depth buffer. This is the smooth curve behind the table.
#pragma once

namespace disc {

struct FogCurve {
    float start = 0;                    // metres ahead of the camera
    float full = 0;
    float power = 1;
    float error = 0;                    // the most it is off the table's own values
};

// `first`: the step where the fog begins, as a weather region names it. Below 0 there is some of it over the nearest step already (the Heavy
// Fog cheat). Quick enough for one a frame.
FogCurve fog_curve(float first);

// The game's own numbers, for the fit and for tests: how much of the fog's colour lies over step `step`, and how far ahead its middle is.
float fog_of_step(float first, int step);
float distance_of_step(int step);

} // namespace disc
