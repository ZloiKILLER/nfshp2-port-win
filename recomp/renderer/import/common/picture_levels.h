// What a picture lacks for a large screen and a smooth filter. The disc's own texels are not changed.
#pragma once
#include "world/texture.h"

namespace disc {

enum class AlphaUse : std::uint8_t {
    none,                               // no matter for what is seen (a gloss map, or not looked at): every texel's colour shows
    see_through,                        // the more of it, the more of the colour
    holes,                              // texels below `cut` are left out
};

// By the picture's own words, for who makes a picture before the surfaces that show it are known. `least`: the lowest alpha in it, 0..1.
// Roads and paint have a gloss map there: a picture says so itself, whatever shows it (checked on every picture of the tracks and cars).
AlphaUse use_of_alpha(bool gloss, bool blended, float least, float cut);

// A texel with no alpha is never seen itself, but a smoothed edge takes in its colour, and the disc has black, grey or white there: it
// gets the colour of the nearest ones that are seen, on every level.
void fill_hidden_colours(world::Texture &texture);

// Halves the last level until there are `levels`: for pictures of the port's own and for those of data/replace. One of the disc has the
// levels it has there and gets no more: the console went no smaller, and on smaller ones the upright bars of a fence are gone.
// Colours weigh by their alpha where it says how much of them is seen. A picture with holes keeps the share of it that is there on the
// screen, or leaves and fences would grow thin with distance. `cut`: 0..1. How the picture is read (wrap, smooth) has to be known by then.
void complete_levels(world::Texture &texture, int levels, AlphaUse use, float cut = 0);

// `part` of `of` on the way from one picture to another of the same size, on every level.
world::Texture mixed(const world::Texture &from, const world::Texture &to, int part, int of);

} // namespace disc
