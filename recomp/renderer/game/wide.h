// The 2D's places on a picture wider than 4:3, and what the port's menus ask of single pieces of it (an icon's width, a running line).
// The rules are in wide_rules.inc. flat.cpp gives every square the game draws and reads the places back at the
// frame's end: only then is it known which letters make a line.
#pragma once
#include <vector>

#include "ps2.h"

#include "native.h"

namespace game {

// The frame begins: which screen is up and by which rules it is drawn. With it the squares of the last frame go.
void wide_begin_frame();
void wide_end_frame();                  // all squares are in: the last ones get their places

// A square in the target's numbers (512 x 448 for the whole screen), corners TL TR BR BL: s, t as the game gives them, w its Q.
struct SquareOwner {
    unsigned long long who = 0;         // the game's object that drew it, 0: none known
    unsigned index = 0;                 // its how manieth square this frame
};
unsigned wide_square(u32 target, u32 texture, const NativeVertex corners[4], u32 key, SquareOwner &owner);       // where it lies in wide_vertices()
const std::vector<NativeVertex> &wide_vertices();

bool wide_now();                        // this frame is shown over the whole window, not in a 4:3 block
bool wide_grid(u32 texture);            // the menus' grid: its lines are drawn past the picture's edges too
bool wide_continues(u32 texture);       // a picture that goes on past its edges without a repeat (the title's, a blueprint)
bool wide_car_select();                 // a car is being chosen
bool picture_fixes();                   // what the PC version puts right in the game's picture; HP2_NATIVEEXACT: as it was
float view_shift(int view);             // the two players' car select: the cars to the picture's middle, in the view's -1..1

} // namespace game
