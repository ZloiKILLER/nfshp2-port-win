// What the Windows side and the renderer (recomp/renderer/game) ask of each other: the game's pictures, the places of the 2D on a wide
// picture, the graphics card.
#pragma once
void native_notice_saved();     // "SAVED" over the picture for a moment
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct NativeVertex {
    float x, y, z;
    uint8_t r, g, b, a;
    float s, t;
    int8_t nx, ny, nz;                      // VU1's normal, 127 is 1.0
    int8_t k;                               // TEX1's K (1/16 of a mip level), the strip's own
    float w;                                // 1 / Q of a GIF packet: the track map is perspective, in 2D
};

// a texture as RGBA8 with the GS's bytes (alpha 0x80 is 1.0), native_tex.cpp
struct NativeTexture {
    int w = 0, h = 0;               // the GS's: 2^TW, 2^TH, what ST 1.0 means. The image's own size can be less
    int image_w = 0, image_h = 0;
    int levels = 1;                 // the game's own
    std::vector<uint32_t> px;       // while it is decoded: the levels one after another. They leave with its NativeTexUpload
    bool glyphs = false;              // a sheet of glyphs (FONT_*, BUTTONSOUT): each quad of it is sampled inside its own cell
    uint32_t sum = 0, frame = 0;
    // the pixels' and the palette's sum as last made, and what vouches that their bytes are still those (native_texture_now, memwatch.h)
    uint32_t raw_sum = 0, raw_bytes = 0;
    uint64_t raw_stamp = 0;
    bool raw_watched = false;
    bool repeat_s = false, repeat_t = false, mag_linear = true, min_linear = true, mip_linear = false;
    bool upscaled = false;          // a replacement larger than the game's: the GPU's filter, the GS's levels do not fit it
    bool loaded = false;            // its pixels were handed over for the GPU and the renderer has not let it go since (g_native_tex_mutex)
    // (build 49) a larger picture that does not change, as replace_texture keeps it: px is empty then, and these are its levels;
    // they leave with its NativeTexUpload
    std::shared_ptr<const std::vector<uint32_t>> shared;
    uint8_t min_a = 0;              // the least alpha of its pixels as last decoded, every level and any replacement (native_tex.cpp)
    char name[28] = {};             // the game's, for the logs
};

// A decoded texture on its way to the GPU. The pixels leave the game's thread with the frame that first draws them, so the renderer's
// thread never reads what the game's is writing; the sampler's settings are the ones the decoding had.
struct NativeTexUpload {
    NativeTexture *tex = nullptr;
    std::vector<uint32_t> px;       // the levels one after another
    std::shared_ptr<const std::vector<uint32_t>> shared;    // (build 49) or these, kept (NativeTexture::shared): px empty then
    int w = 0, h = 0, levels = 1;
    bool repeat_s = false, repeat_t = false, mag_linear = true, min_linear = true, mip_linear = false;
};
// the game's thread stamps a texture it asks for and reads `loaded`, the renderer's lets one go by that stamp: both under this
extern std::mutex g_native_tex_mutex;
void native_texture_take_uploads(std::vector<NativeTexUpload> &out);    // what was decoded since the last call, in order
// The wide menus: a Flailer object's part of a wide picture, 0 by the left edge, 1 by the
// right one. Put as the frontend's file loads (pcmenu.cpp); object 0 forgets them all (the file unloaded).
void native_menu_part(uint32_t object, float k);
float native_menu_part_of(uint32_t object);     // the part native_menu_part was told for the object, -1 none
// A text's button icons (its letters from BUTTONSOUT) drawn in this colour (the object's +92, R G B A by bytes), not the text's: the
// results screens' hints under the pointer (pcmenu.cpp). 0: as the text again; object 0: every one as its text
void native_icon_colour(uint32_t object, uint32_t rgba);
bool native_frame_wide();                       // the frame last made is shown wide (g_frame.wide)
// where the last frame drew a Flailer object on the wide picture, as a shift in the pointer's numbers from where the game drew it
// (window.cpp, window_mouse; pcmenu.cpp, drawn_x); false: not drawn there, or the picture not wide
bool native_drawn_shift(uint32_t object, float &dx);

NativeTexture *native_texture(uint32_t texture_info, uint32_t frame);
void native_texture_take_time(double &ms, uint32_t &decoded);   // the time native_texture decoded in since the last call

float native_narrow();                      // 4:3 over the race's aspect: 1 or less
void native_vk_gpus(std::vector<std::string> &names, std::string &now);    // the graphics cards there are, and the one that draws
bool native_vk_d3d11();                    // Direct3D 11 draws, not Vulkan
void native_vk_cache_exit();               // the window closes: the pipelines' cache written to its file (only then, 2026-12-11 21:40)
int native_vk_works();                     // Vulkan starts here: 1 yes, 0 no, -1 not known yet (Resolution > Renderer's list)
int native_vk_check_run();                 // main's first question: a start for the Vulkan check gives its answer (0 / 1), else -1
int native_vk_width43();                    // the picture's 4:3 middle in pixels (what the menus' 640 come to), 0: not made yet
// this frame: the object (the menus' running line, printed whole and left where it stands) is drawn `gone` pixels of the picture to
// the left of its place, as one piece, cut to `place` pixels from its first letter (0: it does not run now); `moved`: of them since the
// frame before; `home`: where the line starts, in the menus' 640 across
void native_hud_shows(uint32_t object, uint32_t what);     // this frame: the object shows `what` (a menu's row, not the slot it is in now): by that it is
                                            // known again in the next step, not by itself, and pictures between two steps are made of it
void native_hud_whole(uint32_t object, float moved, float gone, float place, float home, float lo = 0, float hi = 0);
bool native_player_car_drawn();             // the last frame drew the first player's car (the race's 3D is up)
// The HUD on a wide picture: the part a Flailer object is put by, from the table of the layout (hud_anchors.h; pcmenu.cpp
// gives them as the object's file loads). k: 0 the left edge, 0.5 the middle, 1 the right edge; x, mid: where the layout has
// the object and the middle of its box there (640 across); kind 0: by k and how far it is from x now, 1: k wherever it is,
// 2: between two places, ax with ak and bx with bk. No part: none of them any more (the file is gone).
struct NativeHudPart {
    float k, x, mid, ax, ak, bx, bk;
    uint8_t kind;
};
void native_hud_part(uint32_t object, const NativeHudPart *part);
int native_aspect();                        // that aspect, 0: 4:3, else the picture's width over its height times 10000: this frame's
