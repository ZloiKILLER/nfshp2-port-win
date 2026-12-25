// Letters of our own for the program's few lines on the screen: drawn from strokes, for when the game's font cannot be had.
#pragma once
#include "world/font.h"
#include "world/texture.h"

namespace app {

struct PlainLetters {
    world::Texture picture;                             // white, the letters in the alpha
    world::Font font;                                   // its texture's id is left empty: the library decides
};
PlainLetters make_plain_letters();

} // namespace app
