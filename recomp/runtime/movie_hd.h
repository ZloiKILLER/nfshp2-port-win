// Movies in a larger picture (native_movie_hd.cpp, 2026-12-04, the user: "AI upscale", the EA logo first).
#pragma once

#include <cstdint>
#include <vector>

// The game has just made frame `index` of the movie `path` (the disc's name, as the game opened it), `w` x `h`. The game's thread
// (native_movie.cpp, ToImage). `rgba`: the texture's pixels it made in colour (0: none this frame); `flipped`: the picture drawn
// is stored bottom row first (the planes always, the colour texture as Flags say); `y`, `u`, `v`: its planes of this frame, which
// the five passes draw (MOVIE_<w>_<h>_Y, _UA, _US, _VA, _VS: the brightness, then the colour added and taken away by their
// palettes, MoviePlayer::BuildYUV2ABGRPalettes).
void movie_hd_decoded(const char *path, int index, int w, int h, uint32_t rgba, bool flipped, uint32_t y, uint32_t u, uint32_t v);

enum MovieHdKind { MOVIE_HD_NONE, MOVIE_HD_PICTURE, MOVIE_HD_BLANK };

// What the texture whose pixels are at `image` shows while its movie has a larger picture: the picture (the colour texture, or the
// brightness pass, which then takes the colour picture whole), blank (the colour passes: they add and take away nothing), or none.
// The stamp is not 0 when it is one of them, and changes with the frame.
uint32_t movie_hd_stamp(uint32_t image, MovieHdKind &kind);

// The larger picture of the frame now shown, in the texture's byte order with `alpha`; false when there is none for it (then the
// disc's picture, every pass of it). It waits for the frame a little: it is decoded a frame ahead as a rule.
bool movie_hd_pixels(std::vector<uint32_t> &px, int &w, int &h, uint8_t alpha);

// Whether the frame now shown has its larger picture (as movie_hd_pixels would say), for the blank passes.
bool movie_hd_ready();

// The window is white round the 4:3 picture (native_vk.cpp, blit_to_window) in a frame that draws the white EA logo: each texture
// the frame asks for (native_tex.cpp, native_texture) is told here, and the frame's end asks (native.cpp).
void movie_white_texture(uint32_t image, uint32_t frame);
bool movie_white_now(uint32_t frame);
