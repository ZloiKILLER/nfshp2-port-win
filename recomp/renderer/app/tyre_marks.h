// The game's rule for how far tyre marks are seen, taken farther and without its steps.
#pragma once

namespace app {

// Farther than in the game: as scenery at Draw Distance 400 %.
inline constexpr float kMarksFarther = 4;

// How dark a point of a mark is, 0..1. strength: what the tyre left there, 0..1; away: metres from the eye; view_h: eView::H, 256
// over the tangent of half the view's angle.
// The game (RenderSkids) goes by the size of a metre in whole points of its screen, 512 across: whole at 10, none at 4, a step at each
// number between, and one size for a set of marks up to 21 m long. Here each point has its own distance: whole up to where the game begins to
// take from it, gone where the last step was, both kMarksFarther times as far.
float mark_seen(float strength, float away, float view_h);
// None of a mark is seen from here on, metres.
float marks_reach(float view_h);

} // namespace app
