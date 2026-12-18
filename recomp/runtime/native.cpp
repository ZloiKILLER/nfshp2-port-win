// The native renderer, the game's side: the draw lists and the strips (native.h). Addresses and formats
// were checked on the retail: handoff.md, "Нативный рендер: списки Ecstasy".
#include "native.h"
#include "stall.h"
#include "phase.h"
#ifdef _WIN32
#include <intrin.h>
#else
#include <chrono>
// the phase meter's ticks where there is no time-stamp counter (arm64): the steady clock's nanoseconds
static inline unsigned long long __rdtsc() { return (unsigned long long)std::chrono::steady_clock::now().time_since_epoch().count(); }
#endif
#include "cores.h"

#include "hw.h"
#include "pcconfig.h"
#include "pcmenu.h"
#include "memwatch.h"
#include "movie_hd.h"
#include "mirror_glass.h"
#include "track_roofs.h"

#include <array>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <unordered_set>
#include <cstring>
#include <condition_variable>
#include <mutex>
#include <thread>

extern FILE *g_hle_log;


// ---- matrices --------------------------------------------------------------------------------
static void mul(float out[16], const float a[16], const float b[16])      // columns: out = a * b
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            out[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

static void read_quads(u32 addr, float *out, int quads) { memcpy(out, host(addr), (size_t)quads * 16); }

// vuiLoadMatricies: the pack's first four quads times the local-world matrix, then each column scaled by
// the fifth quad and offset by the sixth times its w. x/w and y/w are GS pixels, z/w is the Z buffer's.
// Here they are moved to Vulkan's clip space around the target's middle (the sixth quad's x and y).
// The GS clamps Z to its buffer's top. The mirror's and the envmap views' buffers are 16 bits, MaxZ 65535: their depth runs over all of
// Vulkan's range, and the depth clamp does the rest. The 2D they overlay sits at 65535 and has to pass over what clamped there.
static float depth_scale(u32 target)
{
    float top;
    memcpy(&top, host(target + 0x74), 4);
    return top > 0 && top < 1e6f ? 16777216.0f / top * 1.000001f : 1.0f;
}

// the same from the pack's four quads p, its two quads q and the local-world matrix l (null: none) as the port has read them
static void clip_matrix_host(float out[16], const float p[16], const float q[8], const float *l, int half_w, int half_h, float z_scale)
{
    float m[16];
    if (l) mul(m, p, l);
    else memcpy(m, p, sizeof m);
    for (int c = 0; c < 4; c++) {
        float *col = m + c * 4, w = col[3];
        // X/W is a GS pixel (the centre, q[4]/q[7], is 2048): out of the middle by half the target.
        // Z/W is in [2, 4): the VU sends the float's bits to XYZF2, whose Z is above the low four: Z = (Z/W - 2) * 2^22 / 16, larger is
        // nearer. Vulkan's depth is that Z / 2^24, which keeps the fog's Z >> 8 and the 2D's and the particles' Z on the same scale.
        float cw = q[3] * col[3] + q[7] * w;
        out[c * 4 + 0] = q[0] * col[0] / (float)half_w;
        out[c * 4 + 1] = q[1] * col[1] / (float)half_h;
        out[c * 4 + 2] = (q[2] * col[2] + q[6] * w - 2 * cw) / 64 * z_scale;
        out[c * 4 + 3] = cw;
    }
}

// the same in doubles (mid_direct)
static void clip_matrix_d(double out[16], const float p[16], const float q[8], const float *l, int half_w, int half_h, float z_scale)
{
    double m[16];
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            m[c * 4 + r] = l ? (double)p[r] * l[c * 4] + (double)p[4 + r] * l[c * 4 + 1] + (double)p[8 + r] * l[c * 4 + 2] + (double)p[12 + r] * l[c * 4 + 3] : (double)p[c * 4 + r];
    for (int c = 0; c < 4; c++) {
        const double *col = m + c * 4, w = col[3];
        const double cw = q[3] * col[3] + q[7] * w;
        out[c * 4 + 0] = q[0] * col[0] / half_w;
        out[c * 4 + 1] = q[1] * col[1] / half_h;
        out[c * 4 + 2] = (q[2] * col[2] + q[6] * w - 2 * cw) / 64 * z_scale;
        out[c * 4 + 3] = cw;
    }
}

// local 0: the pack alone, the world to the screen
static void clip_matrix(float out[16], u32 pack, u32 local, int half_w, int half_h, float z_scale)
{
    float p[16], l[16], q[8];
    read_quads(pack, p, 4);
    read_quads(pack + 64, q, 2);
    if (local) read_quads(local, l, 4);
    clip_matrix_host(out, p, q, local ? l : nullptr, half_w, half_h, z_scale);
}

// ---- the strip -------------------------------------------------------------------------------
// VIF codes run into a copy of VU memory, as solid-geometry.md has it; addresses 0 header, 1 ADC bits,
// 2.. XYZ (four vertices to three quads), 32.. ST, 52.. colour, 92.. normals.
static const int VU_QUADS = 128;

static s32 sext(u32 v, int bits) { return (s32)(v << (32 - bits)) >> (32 - bits); }

// the vectors a strip is made of, without looking at the format for each element
template <typename T> static inline void unpack_vectors(const u8 *p, u32 n, u32 elems, u32 (*vu)[4])
{
    for (u32 i = 0; i < n; i++)
        for (u32 e = 0; e < elems; e++) {
            T v;
            memcpy(&v, p + (i * elems + e) * sizeof(T), sizeof(T));
            vu[i][e] = (u32)(s32)v;
        }
}

static bool unpack_strip(u32 addr, u32 qwords, u32 vu[VU_QUADS][4])
{
    const u8 *p = host(addr), *end = p + (size_t)qwords * 16;
    while (p + 4 <= end) {
        u32 code;
        memcpy(&code, p, 4);
        p += 4;
        u32 cmd = code >> 24 & 0x7f, num = code >> 16 & 0xff, imm = code & 0xffff;
        if ((cmd & 0x60) != 0x60) {
            if (cmd == 0x14 || cmd == 0x15 || cmd == 0x17) break;  // MSCAL, MSCALF, MSCNT: the packet's end
            continue;
        }
        u32 vn = cmd >> 2 & 3, vl = cmd & 3, usn = imm >> 14 & 1, at = imm & 0x3ff, n = num ? num : 256;
        u32 elems = vn + 1, bits = vl == 3 ? 16 : 32 >> vl;
        size_t bytes = (((size_t)n * elems * bits + 31) / 32) * 4;
        if (vl == 3) bytes = ((size_t)n * 2 + 3) / 4 * 4;
        if (p + bytes > end) return false;
        if (vn != 0 && vl != 3) {
            if (at + n > VU_QUADS) return false;
            if (vn == 3 && vl == 0) memcpy(vu[at], p, (size_t)n * 16);
            else if (vl == 0) unpack_vectors<u32>(p, n, elems, vu + at);
            else if (vl == 1 && usn) unpack_vectors<u16>(p, n, elems, vu + at);
            else if (vl == 1) unpack_vectors<s16>(p, n, elems, vu + at);
            else if (usn) unpack_vectors<u8>(p, n, elems, vu + at);
            else unpack_vectors<s8>(p, n, elems, vu + at);
            p += bytes;
            continue;
        }
        for (u32 i = 0; i < n; i++, at++) {
            if (at >= VU_QUADS) return false;
            if (vn == 0 && vl != 3)         // S-32, S-16, S-8 fill the quad
                vu[at][1] = vu[at][2] = vu[at][3] = 0;
            for (u32 e = 0; e < elems; e++) {
                if (vl == 3) {              // V4-5: RGBA5551, one halfword a quad
                    u16 h;
                    memcpy(&h, p + i * 2, 2);
                    u32 sh = e * 5, v = e == 3 ? (h >> 15) << 7 : ((h >> sh) & 31) << 3;
                    vu[at][e] = v;
                } else if (bits == 32) {
                    memcpy(&vu[at][e], p + (i * elems + e) * 4, 4);
                } else if (bits == 16) {
                    u16 h;
                    memcpy(&h, p + (i * elems + e) * 2, 2);
                    vu[at][e] = usn ? h : (u32)sext(h, 16);
                } else {
                    u8 b = p[i * elems + e];
                    vu[at][e] = usn ? b : (u32)sext(b, 8);
                }
            }
            if (vn == 0 && vl != 3) vu[at][1] = vu[at][2] = vu[at][3] = vu[at][0];
        }
        p += bytes;
    }
    return true;
}

// vuiReferenceStripper: the XYZ quads' ADC bit is bit 15 of VU1's random register, stepped before each vertex. The strip's words at
// address 1 seed it: x and again for the 1st of 12 calls of four vertices, z for the 5th, w for the 9th. A strip runs the last NumLoops + 1
// of the calls, and the first it makes covers seven vertices, as the program looks ahead.
static void strip_adc(const u32 vu[VU_QUADS][4], u32 loops, u32 n, bool out[30])
{
    u32 r = vu[1][0] & 0x7fffff, v = 0;
    for (int call = 11 - (int)loops, first = 1; call <= 11; call++, first = 0) {
        if (call == 0) r = vu[1][0] & 0x7fffff;
        if (call == 4) r = vu[1][2] & 0x7fffff;
        if (call == 8) r = vu[1][3] & 0x7fffff;
        for (int i = first ? 7 : 4; i > 0 && v < n; i--) {
            r = (r << 1 | ((r >> 22 ^ r >> 4) & 1)) & 0x7fffff;
            out[v++] = (r >> 15 & 1) != 0;
        }
    }
    while (v < n) out[v++] = true;
}

static NativeFrame g_frame;
static u32 g_light_garbage;              // directions out of range cleared (HP2_NATIVELOG)
static u32 g_mode;                     // the texture's, from EDMA_SETTARGET
static u32 g_texture;                  // the TextureInfo of AttachTextureEnvDirect
// The car select screen (SELECT_CAR, 0xb5074ab4), the pilot of wide menus (the user, 2026-11-27: "let the car's preview have the
// race's aspect, and let us try the grid as a shader"). With a race aspect wider than 4:3 its frame is wide as a race's is: the
// showroom's 3D by the game's own view widened (HOOK_CreateViewMatricies), the 2D to the edges (unstretch_2d: the hints by
// the left edge, the colours' column by the right one, the rest, the car's name with it, in the middle), and the grid at the top is drawn by
// native.frag (grid_texel) across the whole width with square cells, sharp at any size. Taken once a frame (HOOK_eDisplayFrame).
static const u32 kCarSelectScreen = 0xb5074ab4;
// (and by the same rules the two players' car select, 0x18dc8e52 the upper half and 0x18dc8e53 the lower, its two showrooms widened;
// the user, 2026-11-27, "as on one player", then his variant 2: names and specs by the left edge, the cars in the middle)
static const u32 kCarSelect2P = 0x18dc8e52, kCarSelectOther = 0x18dc8e53;
static bool g_carsel_2p;
static bool g_carsel_now;
// The track select screen (SELECT_TRACK, 0x15417b53) by the car select's rules (the user, 2026-11-27, the menus' second group: the
// track's picture as on 4:3 in the middle, the track's figures by the left edge, the time of day and the rows by the right one):
// pcmenu.cpp, tracksel_parts. Its lap window and its "locked" window slide in as the car select's windows do (the same fractions).
static const u32 kTrackSelectScreen = 0x15417b53;
static bool g_tracksel_now;
// The main menu (NEW_MAIN_MENU, 0xae0f8aa1), the second (the user, 2026-11-27: "the video's place and size stay as they are; only
// the squares are drawn wider"; his answers: the grid's dark fade by the screen's edge, the running line cut at 4:3, the top bar and
// its red line across the screen). Everything of it stays where 4:3 has it and is cut at the 4:3 block's edges (a row sliding in
// from the right, the running line's text coming in, the panel's bars that run past 640), but for the background: the grid
// (native.frag), the two car blueprints that fade one into the other (their black goes on past their edges), and what runs from
// edge to edge (the fade, the shadows, the top bar and its line), which runs across the wide screen (unstretch_2d).
// Since the same day every screen with the main menu's background by its rules (pcmenu.cpp, pc_wide_menu: the modes, Race Setup,
// Challenge, Options and its screens, the gamepad's, the jukebox, the credits, the port's pages), and a window over one of them
// (pc_popup_screen, a question over the screen) keeps it wide, the window in the middle (the user: "all the other screens the same").
static bool g_wide_menu_now;
// The picture of the frame last made is wide (g_frame.wide): the box it is shown in is the race's wider one (native_vk.cpp,
// blit_to_window), and the menus' pointer is read in the same box (window.cpp, window_mouse)
static std::atomic<bool> g_frame_wide_now;
bool native_frame_wide() { return g_frame_wide_now; }
// The title screen (TITLE_SCREEN, 0xb5761d00), the third (the user, 2026-11-27: "upscale this screen and make it wide as the
// others"), while it waits for a button (pc_title_waiting: not its logos and films). Its picture, LOADING (the logo with its lights,
// the grey line above and the orange one below, 512x184 drawn 0..640, the game's own), keeps its
// 4:3 size in the middle, and past its edges its edge columns go on (no repeat): the lines run to the screen's edges, bright on
// the left and dim on the right as the picture has them. The bar under it (TOP_BORDER, edge to edge) runs across; the texts stay
// in the middle as 4:3 has them. The rules are the main menu's (unstretch_2d).
// The loading screen (pcmenu.cpp, pc_loading_screen) by the same (the user, 2026-12-01: "we forgot to adapt the loading screen to 16:9
// and the other sizes"): the same picture, LOADING, and under it a bar from edge to edge with LOADING... in the middle.
static const u32 kTitleScreen = 0xb5761d00;
static bool g_title_now;
static bool grid_texture() { return g_texture && !strcmp((const char *)host(g_texture + 8), "GRID"); }
// (the background's moving picture: the blueprints; on the event tree the same objects show the cars' logos, CARLOGO_*)
static bool blueprint_texture()
{
    if (!g_texture) return false;
    const char *n = (const char *)host(g_texture + 8);
    return !strncmp(n, "GRID_BLUEPRINT", 14) || !strncmp(n, "CARLOGO_", 8);
}
static bool title_texture()
{
    if (!g_texture) return false;
    const char *n = (const char *)host(g_texture + 8);
    return !strcmp(n, "LOADING") || !strcmp(n, "LOADING_FR");
}
static u32 g_frame_no;

// The state of a draw from the texture and the mode. AlphaBits is ALPHA_1's low byte: A, B, C, D by two bits,
// (A - B) C + D with 0 Cs, 1 Cd, 2 zero for A, B, D and 0 As, 1 Ad, 2 FIX for C.
static u32 g_alpha_seen[256];

static u32 g_target_ptr;                 // the eRenderTarget of the last SETTARGET
static u32 g_light_ctx, g_light_mat;
static int g_light = -1;
static u32 g_strip_flags;
static u32 g_draw_target;
struct MidOwner;
static const MidOwner *g_owner;             // the car whose node the list's reader is at (mid_owner_of), or null: the world's

static u32 g_rvm_texture, g_rvm_target;  // the mirror's TextureInfo and target
static u32 g_prev_texture, g_prev_target;  // the screen buffer that holds the last frame

// The shadows' colours (HP2_SHADOWDEBUG=1; the user, 2026-11-27: "a debug build with all the shadows coloured, a colour each").
// Each car's shadows get its own colour (native_shadow.frag, kCarColours: eight, by the car's number in the frame) and each kind
// its own pattern: the sun's solid, its tail past 4 m beyond the car's middle along the ray in diagonal stripes, what lies more
// than a metre below the car's lowest point in a chequer with white; the patch under the car white; the tunnel lamps' in level
// stripes; the game's own polygons (a car with no cell of the map) in a black and white chequer (native.frag); the Ambient
// Occlusion blue. Faint shadows are shown at 35 % at least. Off: as before.
// The track's own shadows too (the user, the same evening: "and the shadows on the track coloured as well"): the tracks lay
// them as polygons of their own over the road and the ground, textures named for a shadow (TREESHADOW, SHADOWBRIDGE,
// W_TREESHADLONGA, ST_BUSH_SHAD ...), all of them near black, laid on by their alpha, (Cs - Cd) As + Cd (AlphaBits 0x44).
// Such a draw of the world's is laid on in upright stripes, a colour a texture by its name (the eight of the cars'), and each
// texture's name goes to speed.log once with its colour.
static const bool g_shadow_debug = getenv("HP2_SHADOWDEBUG") && atoi(getenv("HP2_SHADOWDEBUG")) != 0;
static const u32 kDebugTintFlag = 0x100000;         // NativeDraw::flags: one of the game's shadow polygons (native.frag)
static bool g_debug_tint;                           // the node being read is one
static const u32 kTrackShadowFlag = 0x200000;       // NativeDraw::flags: one of the track's shadow polygons; its colour in bits 22-24
// NativeDraw::flags: a car's blended layer drawn by the GS's whole-number depth test (native_frame_clips; native_vk.cpp, kTieFlag)
static const u32 kTieFlag = 0x20000000;
// (stage B, 2026-12-15) a strip with a seam keeps the PS2's passes: its group's, its jobs' and its bin's draw's bit (native_vk.cpp's
// kSeamFlag; strip_has_seam). The shaders read none of it.
static const u32 kSeamFlag = 0x4000000;
// a texture of the game's shadows of a car: SHADOWRAMP from the sun, <car>_SHADOWIG the patch under it
static bool shadow_texture(u32 texture)
{
    const char *name = (const char *)host(texture + 8);
    const size_t len = strnlen(name, 40);
    return !strcmp(name, "SHADOWRAMP") || (len > 9 && len < 40 && !strcmp(name + len - 9, "_SHADOWIG"));
}
// what HP2_SHADOWDEBUG adds to a draw's flags: the game's shadow polygon of a car, or one of the track's own shadows
static u32 debug_flags()
{
    if (!g_shadow_debug) return 0;
    if (g_debug_tint) return kDebugTintFlag;
    if (!g_texture || g_owner || LB(g_texture + 118) != 0x44) return 0;
    char name[41] = {};
    memcpy(name, host(g_texture + 8), 40);
    const size_t len = strlen(name);
    char up[41] = {};
    for (size_t i = 0; i < len; i++) up[i] = (char)toupper((unsigned char)name[i]);
    if (!strstr(up, "SHAD")) return 0;
    if ((len > 7 && !strcmp(up + len - 7, "_SHADED")) || (len > 6 && !strcmp(up + len - 6, "_SHADE"))) return 0;      // trees
    u32 hash = 2166136261u;
    for (size_t i = 0; i < len; i++) hash = (hash ^ (u8)up[i]) * 16777619u;
    const u32 colour = hash % 8;
    static std::unordered_set<std::string> told;
    if (told.size() < 4096 && told.insert(name).second)
        fprintf(g_hle_log, "shadows debug: the track's shadow %s, colour %u (red green yellow magenta orange cyan purple brown)\n", name, colour);
    return kTrackShadowFlag | colour << 22;
}

// ALPHA_1's low byte: A, B, C, D by two bits, (A - B) C + D with 0 Cs, 1 Cd, 2 zero for A, B, D and 0 As, 1 Ad, 2 FIX for C.
static void set_blend(NativeDraw &d, u32 bits, u32 fix)
{
    u32 a = bits & 3, b = bits >> 2 & 3, cc = bits >> 4 & 3, dd = bits >> 6 & 3;
    d.blend = NB_OPAQUE;
    if (dd == 1) {
        if (a == b) d.blend = NB_KEEP;
        else if (a == 0 && b == 1) d.blend = cc == 1 ? NB_LERP_DEST : NB_ALPHA;
        else if (a == 0 && b == 2) d.blend = cc == 1 ? NB_DEST : NB_ADD;
        else if (a == 2 && b == 0) d.blend = NB_SUB;
    }
    d.blend_fix = cc == 2 ? fix / 128.0f : -1;
}

static void set_draw_state(NativeDraw &d)
{
    d.rt = -1;
    d.snap_x = d.snap_y = 0;
    d.view[0] = d.view[1] = 0;
    d.view[2] = 512;
    d.view[3] = 448;
    if (g_target_ptr) {
        d.view[0] = (float)(s32)LW(g_target_ptr + 0x14);
        d.view[1] = (float)(s32)LW(g_target_ptr + 0x18);
        d.view[2] = (float)(s32)LW(g_target_ptr + 0x1c);
        d.view[3] = (float)(s32)LW(g_target_ptr + 0x20);
    }
    d.tfx = 0;
    d.lod_l = 0;
    d.depth_test = !g_target_ptr || LW(g_target_ptr + 0x44) != 1;
    d.target = (u8)g_draw_target;
    d.flags = (u16)g_strip_flags | debug_flags();
    d.car = g_owner != nullptr;
    d.light = g_light;
    d.depth_write = (g_mode & 2) != 0;
    d.alpha_test = !(g_mode & 1);
    d.blend = NB_OPAQUE;
    d.blend_fix = -1;
    d.scroll_s = d.scroll_t = 0;
    d.scroll_ds = d.scroll_dt = 0;
    d.tex = nullptr;
    // the game's clock (the scroll's time below) at the first draw of each frame, and the seconds from the frame before's by the
    // same scale: the way a smooth scroll goes in a frame (none on the first frame or after a stop of more than 0.1 s)
    static u32 tick_frame = ~0u, ticks_now;
    static float tick_dt;
    if (tick_frame != g_frame_no) {
        const u32 tw = LW(g_pc_ctx->r[28].w[0] - 19576), scale = LW(g_pc_ctx->r[28].w[0] - 32704);
        float sc;
        memcpy(&sc, &scale, 4);
        tick_dt = tick_frame == g_frame_no - 1 ? sc * (float)(s32)(tw - ticks_now) : 0.0f;
        tick_frame = g_frame_no, ticks_now = tw;
    }
    if (!g_texture) return;
    d.tfx = LB(g_texture + 0x4e);
    d.lod_l = LB(g_texture + 0x71);
    u32 bits = LB(g_texture + 118);
    g_alpha_seen[bits]++;
    set_blend(d, bits, LB(g_texture + 119));
    // TextureInfo::GetScroll: time, ScrollType +0x79, speeds +0x7c, +0x80, step +0x84
    if (LB(g_texture + 121)) {
        u32 tw = LW(g_pc_ctx->r[28].w[0] - 19576), scale = LW(g_pc_ctx->r[28].w[0] - 32704);
        float t, speed[2], step;
        memcpy(&t, &scale, 4);
        t *= (float)(s32)tw;
        memcpy(&speed[0], host(g_texture + 124), 8);
        memcpy(&step, host(g_texture + 132), 4);
        if (LB(g_texture + 121) == 2 && step != 0) t = (float)(int)(t / step);
        float us = t * speed[0], ut = t * speed[1];
        d.scroll_s = us - (float)(int)us;
        d.scroll_t = ut - (float)(int)ut;
        // its way in this frame, for the pictures between (the stepped one, ScrollType 2, stays as the frame has it)
        if (LB(g_texture + 121) != 2 && tick_dt > 0.0f && tick_dt <= 0.1f) d.scroll_ds = speed[0] * tick_dt, d.scroll_dt = speed[1] * tick_dt;
    }
    // the speed blur (nitro): the last frame laid over the view, and the radial blur's texture. Bloom goes before these (bloom_end)
    d.blur = g_texture && (g_texture == g_prev_texture || g_texture == LW(g_pc_ctx->r[28].w[0] - 25124));     // pTextureInfoRadialBlur
    if (g_texture == g_rvm_texture) d.rt = NATIVE_RT_MIRROR;
    else if (g_texture == g_prev_texture) d.rt = NATIVE_RT_PREVIOUS;
    else d.tex = native_texture(g_texture, g_frame_no);
    if (d.tex) d.tex_mode = native_tex_mode(*d.tex), d.tex_upscaled = d.tex->upscaled, d.tex_min_linear = d.tex->min_linear, d.tex_min_a = d.tex->min_a;
    // the car select's grid: its lines by native.frag's formula, from the texture's own colour (grid_texel)
    if (d.tex && (g_carsel_now || g_tracksel_now || g_wide_menu_now || g_title_now) && g_target_ptr && (LW(g_target_ptr) == 0 || LW(g_target_ptr) == 3)) {
        if (g_title_now) {
            if (title_texture()) d.tex_mode &= (uint16_t)~1u;      // past its own edges, its edge columns: the lines go on
        } else if (grid_texture()) d.tex_mode |= kNativeTexGrid;
        else if (g_wide_menu_now && blueprint_texture()) d.tex_mode &= (uint16_t)~1u;   // past its own edges, its black edge (unstretch_2d)
    }
}

// ---- a strip draw's state once a list (2026-11-24) ------------------------------------------------------------------------------
// set_draw_state reads the target's rectangle and depth test, the texture's blend, filter and scroll, and asks for the texture: the
// same answers for every draw of strips of one list (a list is one texture's, read in one go with nothing of the game running in
// between), and a list of the scenery's has hundreds of draws. So the first draw's state is kept and the others take it: while the
// list, the texture, the target, its mode and the picture are what they were. Every field set_draw_state sets is copied (a field
// added there is to be added here); the flags and the light are each draw's own. HP2_STATEKEEP=0: asked for every draw, as before.
static const bool g_state_keep = !(getenv("HP2_STATEKEEP") && atoi(getenv("HP2_STATEKEEP")) == 0);
static u32 g_list_serial;                   // counted up by every list read
static struct {
    bool have;
    u32 list, texture, target, mode, draw_target, bits;
    NativeDraw d;
} g_state_kept;

static void strip_state(NativeDraw &d)
{
    auto &k = g_state_kept;
    if (g_state_keep && k.have && k.list == g_list_serial && k.texture == g_texture && k.target == g_target_ptr && k.mode == g_mode &&
        k.draw_target == (u32)g_draw_target) {
        const NativeDraw &s = k.d;
        d.rt = s.rt;
        d.snap_x = s.snap_x, d.snap_y = s.snap_y;
        memcpy(d.view, s.view, sizeof d.view);
        d.tfx = s.tfx;
        d.lod_l = s.lod_l;
        d.depth_test = s.depth_test;
        d.target = s.target;
        d.depth_write = s.depth_write;
        d.alpha_test = s.alpha_test;
        d.blend = s.blend;
        d.blend_fix = s.blend_fix;
        d.scroll_s = s.scroll_s, d.scroll_t = s.scroll_t;
        d.scroll_ds = s.scroll_ds, d.scroll_dt = s.scroll_dt;
        d.tex = s.tex;
        d.tex_mode = s.tex_mode, d.tex_upscaled = s.tex_upscaled, d.tex_min_linear = s.tex_min_linear, d.tex_min_a = s.tex_min_a;
        d.flags = (u16)g_strip_flags | debug_flags();
        d.car = g_owner != nullptr;
        d.light = g_light;
        if (g_texture) g_alpha_seen[k.bits]++;          // (HP2_NATIVESTATS counts the draws by their blend)
        return;
    }
    set_draw_state(d);
    k.have = true;
    k.list = g_list_serial, k.texture = g_texture, k.target = g_target_ptr, k.mode = g_mode, k.draw_target = (u32)g_draw_target;
    k.bits = g_texture ? LB(g_texture + 118) : 0;
    k.d = d;
}
static float g_clip[16];
static bool g_clip_stale;                   // the target, the pack or the local-world changed since g_clip was made (update_clip)
static void clip_now();
static bool g_clip_new = true;
static struct { u64 strips, bad, verts, tris, lists; } g_stat;

static u32 g_target, g_pack, g_local;       // the list's state: the eRenderTarget, the matrix pack, the local-world matrix

// a 4 x 4 matrix inverted (by its cofactors, in doubles: the view's matrix has entries from 1e-17 to 2); false if it has no inverse
static bool invert4d(const double *a, double *out)
{
    double inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (det == 0) return false;
    for (int i = 0; i < 16; i++) out[i] = inv[i] / det;
    return true;
}
static bool invert4(const float *m, float *out)
{
    double a[16], inv[16];
    for (int i = 0; i < 16; i++) a[i] = m[i];
    if (!invert4d(a, inv)) return false;
    for (int i = 0; i < 16; i++) out[i] = (float)inv[i];
    return true;
}

// The matrix pack the scenery of a target is drawn with (DrawAScenery's strips: the world's own, no local matrix of a model's), by
// the target: the view's projection is in it (mid_direct)
static struct {
    u32 target, pack;
} g_view_pack[16];
static void note_view_pack(u32 target, u32 pack)
{
    for (auto &v : g_view_pack)
        if (v.target == target || !v.target) {
            v.target = target;
            v.pack = pack;
            return;
        }
}

// what the strip's lighter reads, once per pair in a frame
static void update_light()
{
    if (!g_light_ctx || !g_light_mat) {
        g_light = -1;
        return;
    }
    static u32 last_ctx, last_mat, last_frame = ~0u;
    if (g_light >= 0 && last_frame == g_frame_no && last_ctx == g_light_ctx && last_mat == g_light_mat) return;
    last_ctx = g_light_ctx;
    last_mat = g_light_mat;
    last_frame = g_frame_no;
    NativeLight l;
    memcpy(l.q[0], host(g_light_ctx), 18 * 16);
    memcpy(l.q[18], host(g_light_mat), 4 * 16);
    g_frame.lights.push_back(l);
    g_light = (int)g_frame.lights.size() - 1;
}

// The PC's own: what the PS2's picture has and nobody wants. HP2_NATIVEEXACT=1 leaves them, to hold the picture against the old path's.
static bool pc_fixes()
{
    static const bool on = !getenv("HP2_NATIVEEXACT");
    return on;
}

// Each glyph sampled inside its own cell (issue 34 of the release repo, "black vertical lines between characters", 2026-11-27). On the
// glyph sheets the glyphs stand edge to edge (FONT_IMPACTNORMAL, the menu's rows: the column right after 'a' is the outline of 'E',
// a capital's height). FlailerTextChunk::RenderCharacter (0x141a98; the button icons too, through RenderHelpCharacter) gives a glyph
// of the cell x..x+w the texture's place (x + 0.5) / W to (x + w + 0.5) / W, and the same down: half a texel on, so that at the PS2's
// own size each pixel falls on a texel's middle. On a larger picture the quad's last pixels go on toward the middle of the column
// past the cell, the next glyph's, and the filter takes nearly all of it there: a dark line at the right of a letter (a|c, E|x, R|).
// Multisampling adds to it: a pixel the edge only partly covers is shaded at its middle, out past the quad. So the sampling is held
// inside the glyph's own cell, the quad's rectangle half a texel back, from the middle of its first texel to that of its last, in
// the fragment shader (native.frag, in_cell). (Tried first and not enough: moving the quads in by half a texel, and holding the
// sampling inside the quad's rectangle as it is, both of which still left half of the next glyph's column.)
//  - Only the glyph sheets (NativeTexture::glyphs): a picture laid out of several quads wants its filter across their seams.
//  - The rectangles go among the frame's lights (native.vert's L, vec4s), 22 to a NativeLight; a quad's vertices carry the number
//    of its rectangle + 1 in their normal's bytes (7 bits of each, x lowest), which a draw of the 2D layer does not use; the draw has
//    kRectFlag. A quad: two triangles over one upright rectangle, straight (w 1), the texture the way up the quad is.
static const u32 kRectFlag = 0x80000;       // native.vert's RECT
static u32 g_rect_frame = ~0u;
static int g_rect_light = -1, g_rect_used = 22;
static void rect_quads(u32 first, size_t first_draw)
{
    const size_t n = g_frame.vertices.size() - first;
    if (!n || n % 6 || g_frame.draws.size() <= first_draw) return;
    const NativeTexture *t = g_frame.draws.back().tex;
    if (!t || !t->glyphs || t->repeat_s || t->repeat_t) return;
    for (size_t i = first_draw; i < g_frame.draws.size(); i++)
        if (g_frame.draws[i].tex != t || g_frame.draws[i].rt >= 0) return;
    if (!g_texture) return;
    if (g_rect_frame != g_frame_no || g_rect_light < 0 || g_rect_light >= (int)g_frame.lights.size()) g_rect_frame = g_frame_no, g_rect_light = -1, g_rect_used = 22;
    const float half_s = 0.5f / (float)(1 << LB(g_texture + 0x48)), half_t = 0.5f / (float)(1 << LB(g_texture + 0x49));
    bool any = false;
    for (size_t at = 0; at < n; at += 6) {
        NativeVertex *v = &g_frame.vertices[first + at];
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y, s0 = v[0].s, s1 = v[0].s, t0 = v[0].t, t1 = v[0].t;
        for (int i = 1; i < 6; i++) {
            x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x), y0 = std::min(y0, v[i].y), y1 = std::max(y1, v[i].y);
            s0 = std::min(s0, v[i].s), s1 = std::max(s1, v[i].s), t0 = std::min(t0, v[i].t), t1 = std::max(t1, v[i].t);
        }
        if (x1 <= x0 || y1 <= y0 || s1 <= s0 || t1 <= t0) continue;
        bool quad = true;
        for (int i = 0; i < 6 && quad; i++)
            quad = (v[i].x == x0 || v[i].x == x1) && (v[i].y == y0 || v[i].y == y1) && (v[i].x == x1) == (v[i].s == s1) &&
                   (v[i].y == y1) == (v[i].t == t1) && v[i].w == 1.0f;
        if (!quad) continue;
        if (g_rect_used == 22) {
            if ((int)g_frame.lights.size() + 1 > (int)kNativeLightsMost) return;
            g_rect_light = (int)g_frame.lights.size();
            g_frame.lights.emplace_back();
            g_rect_used = 0;
        }
        const u32 index = (u32)g_rect_light * 22 + (u32)g_rect_used + 1;
        if (index >= (1u << 21)) return;
        // the glyph's cell: the quad's rectangle half a texel back (RenderCharacter's +0.5, above), in the game's texels
        float *r = g_frame.lights[g_rect_light].q[g_rect_used++];
        r[0] = s0 - half_s, r[1] = t0 - half_t, r[2] = s1 - half_s, r[3] = t1 - half_t;
        // and the quad shows that cell itself, edge to edge (issue 45, 2026-12-01: "the left side of the letters is clipped", O of Off,
        // V of Visual, others after Alt+Enter). With the +0.5 kept the quad went from the middle of the cell's first column to the
        // middle of the next glyph's: on a picture larger than the PS2's the first column had half its width and the last one and a
        // half (the half past it held to the cell, above), so a letter's left outline came out thin or gone, by where the half
        // texel fell on the pixels. Without it every column has its whole width; the right edge is the cell's own, further from the
        // next glyph than it was, and the sampling stays inside the cell as before.
        for (int i = 0; i < 6; i++) v[i].s -= half_s, v[i].t -= half_t;
        for (int i = 0; i < 6; i++) v[i].nx = (s8)(index & 127), v[i].ny = (s8)(index >> 7 & 127), v[i].nz = (s8)(index >> 14 & 127);
        any = true;
    }
    if (any)
        for (size_t i = first_draw; i < g_frame.draws.size(); i++) g_frame.draws[i].flags |= kRectFlag;
}

// The mirror's frame starts a column in on its target and its texture's last column is not clean, so the target's first two columns are a
// line beside the frame. They are the right edge of the mirror on the screen, past the frame: the quad stops short of them.
static void trim_mirror(u32 first)
{
    if (g_frame.vertices.size() != first + 6) return;
    NativeVertex *v = &g_frame.vertices[first];
    float x0 = v[0].x, x1 = v[0].x;
    for (int i = 1; i < 6; i++) x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x);
    float at_right = 0, at_left = 0;
    for (int i = 0; i < 6; i++) (v[i].x == x1 ? at_right : at_left) = v[i].s;
    if (x1 <= x0 || at_right == at_left) return;
    float part = 2.0f / (float)LW(g_rvm_target + 0x1c);     // of the target
    float width = x1 - x0;
    for (int i = 0; i < 6; i++)
        if (v[i].x == x1) {
            v[i].s += (at_left - at_right) * part;
            v[i].x -= width * part;
        }
}

// ---- the wide race ---------------------------------------------------------------------------
// The 3D is widened by the game's own view (HOOK_CreateViewMatricies): the target keeps its 512 pixels across, and the picture
// shows them wider, so what the game places in those pixels in 2D would come out stretched. So 2D is narrowed again, as a whole:
// the HUD's panels keep to the screen's left and right edges, the rest to its middle, nothing changes shape.
// The race's aspect for the frame being made: the setting's, no wider than the window (pc_aspect). Taken once a frame, as the last one is
// handed over: the window goes fullscreen and back on its own thread, and a frame's lists and its picture must have one aspect.
static int g_aspect_now = -1;
int native_aspect()
{
    if (g_aspect_now < 0) g_aspect_now = pc_aspect();
    return g_aspect_now;
}

float native_narrow()
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return 1.0f;
    // any shape wider than 4:3 (2026-11-17: 21:9, 32:9 and the rest; it was 16:10 and 16:9 alone)
    const int aspect = native_aspect();
    return aspect > 13334 ? (4.0f / 3.0f) / ((float)aspect * 0.0001f) : 1.0f;
}

// The packets of a Flailer object and its pieces: a text goes as one thing, not glyph by glyph. One object can hold pieces far apart
// that share a texture (the last lights under the mirror and the panel by the right edge), and each of them goes on its own.
struct StripSpan {
    float x0, x1, whole;                                    // whole: the middle of the line of text the span is part of
};
static std::unordered_map<u32, std::vector<StripSpan>> g_packet_spans;
static std::vector<StripSpan> g_strip_spans;

// Whose a packet of the 2D layer is (the HUD in a picture between two frames, hud_between): taken from the game where the packet is
// made, kept by the packet's address till the lists are read.
//  - A Flailer object's (a text, a bitmap; the HUD is made of them): its strip is being rendered (FlailerStrip::Render, 0x145950).
//    The strip is made anew whenever the object changes, but it has its object at +8 (the constructor, 0x145758), and the object
//    stays. The group is the object and which of its strips this frame it is (an object rendered several times a frame, a list's
//    rows through one text object, has a strip each time, in the same order every frame); the index is the poly's place in the
//    strip, the strips chained to it (+32, another texture of the same object) counted on.
//  - The track map's (TrackMap::Render, 0x1bade8: the map's pieces and the cars' markers, straight through ePoly::Render): the
//    group is the map, the index the poly's place among all it draws.
// Anything else of the layer has no owner and is drawn in every picture as the frame has it.
struct HudWho {
    u64 group;
    u32 index;
    float x;                                // the object's own place across as its strip was rendered (FlailerObjectChunk +48)
};
static std::unordered_map<u32, HudWho> g_packet_who;
static u64 g_hud_group;                     // whose packets are being made now; 0: nobody's
static u32 g_hud_index;
static float g_hud_x;
static int g_hud_strips;                    // FlailerStrip::Render inside itself (a chained strip)
static std::unordered_map<u32, u32> g_hud_times;        // a Flailer object's strips rendered this frame so far
struct HudDraw {
    u32 draw;                               // in g_frame.draws
    u64 group;
    u32 index;
    u32 tex;                                // the game's TextureInfo, for HP2_HUDAUDIT's names
};
static std::vector<HudDraw> g_hud_draws;    // this frame's draws of packets that have an owner
// ---- what stays at the frame's 60 in the pictures between (2026-12-11, the user's "Да, писать"): always on, cheap. The draws of
// the last 30 s of pictures between that are left as the frame has them, by their texture: a line a kind in speed.log with the 8
// most drawn, every 1800 frames (still60_write); no line for a kind with none. HP2_MIDAUDIT and HP2_HUDAUDIT say it all, this the
// names to look at.
enum { S60_SHEET, S60_FLAT, S60_NO_VIEW, S60_JUMPED, S60_RESHAPED, S60_NO_OWNER, S60_KINDS };
static const char *const kStill60[S60_KINDS] = {"3D, a sheet at the lens", "3D, no depth test", "3D, no view known", "2D, jumped",
                                                "2D, another shape than the frame before", "2D, no owner (not followed)"};
struct Still60 {
    char name[25];
    u64 n;
};
static std::unordered_map<u32, Still60> g_still60[S60_KINDS];      // by texture
static void still60(int kind, u32 texture, u32 n = 1)
{
    auto &m = g_still60[kind];
    auto it = m.find(texture);
    if (it == m.end()) {
        if (m.size() >= 512) return;
        Still60 row = {};
        strncpy(row.name, texture ? (const char *)host(texture + 8) : "(no texture)", 24);
        it = m.emplace(texture, row).first;
    }
    it->second.n += n;
}
static std::unordered_map<std::string, int> g_hud_strangers;       // HP2_HUDAUDIT: the layer's packets with none, by texture
static inline u64 hud_group(u32 kind, u32 who, u32 time) { return ((u64)kind << 60) ^ ((u64)time << 32) ^ who; }
static void run_line_move(u32 data, u32 first, size_t first_draw, float ox);

// The 2D of a wide frame. The game lays it out for 4:3; on a wider picture every piece is narrowed by the same factor, and what matters is
// where: the HUD's left part keeps to the left edge, its right part to the right edge, the middle (the mirror and its lights, 160..351, and
// the messages) to the middle. A piece is placed by the middle of the line it belongs to, never by its own: letters of one line placed one
// by one come apart where the line crosses from one part to the next ("Led          a lap").
//
// The lines are found from what was drawn, at the frame's end (resolve_wide_2d), not from the game's objects: a message that slides or grows
// in is drawn by its animation, outside the objects' own lists, and the lines made from those lists (find_lines) never saw it. Until then the
// layer's quads are only written down.
struct Wide2D {
    u32 first, count;                                       // into g_frame.vertices
    float x0, x1, y0, y1, ox;                               // x without the target's offset
    u32 packet, mark;                                       // the packet (its strip's spans), and what the quad shows: its texture and corner
    bool edges;
    u64 who;                                                // the game's object that drew it (g_packet_who's group), 0: none known
    u32 tex;                                                // its TextureInfo (for the log's names)
};
static std::vector<Wide2D> g_wide_2d;
// The developers' readout (the Debug menu's frame rates, the car's place, the distance: "C: 79fps", "G: 4934fps", "0.215 km") is
// the screen's printf: FlailerRenderManager::RenderScreenPrintf (0x146190) renders the text objects of a screen of its own
// (0xd1d43ff1) while any were printed this frame. On a wide picture its lines keep to the picture's left edge whatever else is
// up: with the pause menu over the race the 2D is narrowed to the middle as a whole, and the readout stood in the menu's rows
// (the user's picture, 2026-11-24: "can the debug data go by the edges of the aspect in use too, so that they are at the edge").
// The packets made inside that call are marked by their address, as the HUD's owners are (g_packet_who).
static bool g_printf_now;
static std::unordered_map<u32, bool> g_packet_edge;

// A 2D packet's tags by its data's address, as each EDMA_DIRECT packet gets them when it is handed to a list (HOOK_AddData): the
// FlailerStrip's spans, whose HUD object it is, a debug print's edge. direct_rules reads them by the same address.
static void tag_2d(u32 key)
{
    if (!g_strip_spans.empty()) g_packet_spans[key] = g_strip_spans;
    if (g_hud_group) g_packet_who[key] = {g_hud_group, g_hud_index++, g_hud_x};
    if (g_printf_now) g_packet_edge[key] = true;
}

// The part of the picture a HUD object is put by, known from the layout itself (the user, 2026-11-26, after two evenings of
// pieces put by what happened to be drawn near them: "why not settle it at the root?", and of the ways offered: "B"). The
// HUD is Flailer objects of a file, each at a place the layout gives it; tools/recomp/make_hud_anchors.py works out from that
// file which part of a wide picture each belongs to (by the middle of its box, with the few the numbers do not say right
// named there; drawn for the user's eye at 16:9, 21:9 and 32:9 before it was built), pcmenu.cpp gives every object of a loaded
// screen its part, and a quad of such an object is put here at once, by that part and nothing else: it keeps it for as long
// as it lives, whatever is drawn beside it, so there is nothing to jump.
//
// The game moves its objects: an animation writes the object's own place and size frame by frame (HudAnimator::DoAnimation,
// 0x23b788: +48, +52, +56, +60), and plain code puts some where the layout does not have them at all (the user, the same
// day: "can you see by the code how the elements' animations go, and write it all into the anchors?"). By the code: a
// pursuit's star comes from 300 to the left of its place, four times its size (UpdatePursuitMeter, 0x17c380); a score's
// words stand at 530, 236 and leave by 90, -100 (StartScore), on the two players' screens as well, where the layout has
// them in the middle; the place number's and the speed's second copies grow or drop from where the first stands; the
// wrong way sign shows at 258 and parks 105, 95 or 240 to the left (HudStartWrongWay, 0x17c888); a gauge's needle and
// backing, which the layout keeps off the screen at the left, are put on the car's own gauge (SetHudFeatures); the marks
// of the cars behind run from 120 to 520 (DrawTracker, 0x17c278). So an object's number is its part's and what the
// parts' blend (hud_blend: the same places as a moving line's, wide_place) changes by between where the layout has it and
// where it is now, the object's own place read as its strip is rendered. Standing where the layout has it, that is the
// part itself; moved inside one part, still the part; taken from the middle to a side, it goes there evenly with the
// way; put by code in another part, it is in that part. One number for all the object's quads, and no step in it
// anywhere. Two kinds the table names apart: one that keeps its part wherever it is (the marks of the cars behind), one
// with two places and a part for each (the wrong way sign: the middle where it shows, the left where it parks).
// What has no part (drawn outside the Flailer's strips: the mirror, the track's map; the screens that are no HUD) goes the
// old way, by the lines of each frame (resolve_wide_2d). hp2.ini's hud_anchors=0: everything the old way.
static std::unordered_map<u32, NativeHudPart> g_hud_part;
void native_hud_part(uint32_t object, const NativeHudPart *part)
{
    if (!object || !part) g_hud_part.clear();
    else g_hud_part[object] = *part;
}
// the menus' own (the car select pilot): a Flailer object's part, as native_menu_part was told (pcmenu.cpp)
static std::unordered_map<u32, float> g_menu_part;
// A text's span on the screen, its letters together: the game draws a text's letters a few at a time, so one draw's middle is not
// the text's. Each frame gathers every placed object's (parts 3 and 4) from its draws, as the game gives them, and the next frame
// places it by that (a text that does not move: the car select's windows).
// (and its part, and how high it is: the selection's flash finds by them the text it copies)
struct MenuSpan {
    float x0, x1, y0, y1, part;
};
static std::unordered_map<u32, MenuSpan> g_span_now, g_span_last;
static std::unordered_map<u32, float> g_anchor_now;           // a text's left end this frame: its first draw's
void native_menu_part(uint32_t object, float k)
{
    if (!object) g_menu_part.clear();
    else g_menu_part[object] = k;
}
static std::unordered_map<u32, u32> g_icon_colour;            // native_icon_colour
void native_icon_colour(uint32_t object, uint32_t rgba)
{
    if (!object) g_icon_colour.clear();
    else if (rgba) g_icon_colour[object] = rgba;
    else g_icon_colour.erase(object);
}
float native_menu_part_of(uint32_t object)
{
    const auto known = g_menu_part.find(object);
    return known != g_menu_part.end() ? known->second : -1.0f;
}

// the parts' numbers blended, by a middle in the layout's 640: 0 to the left of 147.5, 0.5 from 227.5 to 400, 1 past 480
static float hud_blend(float m)
{
    return m < 147.5f ? 0.0f : m < 227.5f ? (m - 147.5f) / 160.0f : m <= 400.0f ? 0.5f : m <= 480.0f ? 0.5f + (m - 400.0f) / 160.0f : 1.0f;
}

// Where the 2D's objects were drawn on a wide picture, for the pointer (pcmenu.cpp, drawn_x). The zones the mouse reads (a hint,
// a row, a value's arrow, a question's button) were worked out from the object's place by the rules of the edges alone (parts 0
// and 1): the car and track selects' windows (their texts keep their left ends at the game's fraction of the screen), the
// questions' buttons (no rule at all) and whatever the lines placed (resolve_wide_2d) were read at their 4:3 places. The more
// the picture's width, the further from what is drawn: on 16:9 a zone still caught its button by its slack, on 21:9 and wider
// it missed (the user, 2026-12-11: "the touch zones of the buttons in the menus and the races, wider than 16:9, do not match
// where the buttons are"; issue 67). So each object's left end is taken as the game drew it and again where the picture put it,
// once the frame's 2D is placed, and the zone goes by as much: in the pointer's numbers (window.cpp, window_mouse: 256 + (x -
// 256) / f across the wide picture) a narrowed piece has its 4:3 size, so one shift holds for all of the object. The first piece
// of an object in a frame speaks for it (one text drawn in several places, a list's rows, is placed alike).
struct DrawnPiece {
    u32 object, first, n;
    float ox, lo;                           // the target's origin; the left end as the game drew it
};
static std::vector<DrawnPiece> g_drawn_pieces;
static std::unordered_map<u32, float> g_drawn_shift;        // the last frame's: the object's shift in the pointer's numbers
bool native_drawn_shift(uint32_t object, float &dx)
{
    const auto it = g_drawn_shift.find(object);
    if (it == g_drawn_shift.end()) return false;
    dx = it->second;
    return true;
}
static void drawn_shifts_end()
{
    g_drawn_shift.clear();
    const float f = native_narrow();
    if (f < 1.0f)
        for (const DrawnPiece &p : g_drawn_pieces) {
            if ((size_t)p.first + p.n > g_frame.vertices.size()) continue;
            float lo = 1e9f;
            for (u32 i = 0; i < p.n; i++) lo = std::min(lo, g_frame.vertices[p.first + i].x - p.ox);
            g_drawn_shift.try_emplace(p.object, 256.0f + (lo - 256.0f) / f - p.lo);
        }
    g_drawn_pieces.clear();
}

static float wide_place(float m, bool edges, bool moving, float f);
static bool dumping();
static void unstretch_2d(u32 first, u32 data, float ox)
{
    float f = native_narrow();
    u32 id = LW(g_target_ptr);
    if (id == 7 || id >= 8) return;
    size_t n = g_frame.vertices.size() - first;
    if (!n) return;
    bool layer = id == 0 || id == 3;
    if (g_carsel_2p) {                      // (which targets the two players' car select draws its 2D into: said once each)
        static u32 told;
        if (!(told & (1u << (id & 31)))) told |= 1u << (id & 31), fprintf(g_hle_log, "native: the two players' car select draws 2D into target %u%c", id, 10);
    }
    u32 radial = LW(g_pc_ctx->r[28].w[0] - 25124);          // pTextureInfoRadialBlur
    if (!layer && g_texture && (g_texture == radial || g_texture == g_prev_texture)) return;    // the whole view, cut in four
    bool edges = pc_hud_up() || g_packet_edge.count(data) != 0 || g_carsel_now || g_tracksel_now;
    const auto owner = g_packet_who.find(data);
    const u64 who = owner != g_packet_who.end() ? owner->second.group : 0;
    if (layer && who >> 60 == 1) {          // a Flailer object's: its left end before the wide picture moves it (drawn_shifts_end)
        float lo = 1e9f;
        for (size_t i = 0; i < n; i++) lo = std::min(lo, g_frame.vertices[first + i].x - ox);
        g_drawn_pieces.push_back({(u32)who, first, (u32)n, ox, lo});
    }
    // The song's window (the jukebox's chyron, GLOBALB 0x54987eb2: part 9, pcmenu.cpp chyron_parts) in the menus: by the left edge
    // at its 4:3 margin and size, raised above the hints' row (on 4:3 it covers Help for its 5 s). Shown and hidden as the game
    // does it (the user, 2026-11-27: "the song's window by the edge on every aspect"; 2026-11-28, after a slide in and out: "take
    // the animation off altogether, the game's own behaviour, only keep it by the side"). Over a race as well: the screens shown
    // there (the starting grid, the pause menu, the results) left it in the 4:3 block, over their Next hint (the user, 2026-12-11:
    // "the songs' window on loading a race does not go to its place as on the other screens"). Raised only where a screen's hints
    // are (pc_song_window_raised); while driving, counting down and in a replay it keeps the game's height, by the left edge.
    if (layer && who >> 60 == 1)
        if (const auto known = g_menu_part.find((u32)who); known != g_menu_part.end() && known->second > 8.5f) {
            const bool hints = pc_song_window_raised();
            const float raise = hints ? 36.0f * (float)(s32)LW(g_target_ptr + 0x20) / 480.0f : 0.0f;     // 36 of 480, above the hints' row
            for (size_t i = 0; i < n; i++) {
                NativeVertex &v = g_frame.vertices[first + i];
                v.x = ox + (v.x - ox) * f;
                v.y -= raise;
            }
            return;
        }
    // The car select's grid: not narrowed, not stretched. Its quads keep their places across the whole wide picture, and their
    // texture's s is spread about the middle by as much, so the cells stay square and more of them reach the sides (native.frag
    // draws the lines, so past the texture's own edge there is grid as well). A quad's s goes linearly with its x; that line is
    // spread about x = 256, the 4:3 middle, so a grid of several quads stays one grid.
    // The wide menus (g_wide_menu_now: the main menu and the screens with its background): their own rules, whole. The title screen (g_title_now) by the same.
    if (layer && (g_wide_menu_now || g_title_now)) {
        const float lo = ox + 256.0f - 256.0f * f, hi = ox + 256.0f + 256.0f * f;     // the 4:3 block, in the target's numbers
        float menu_part = -1.0f;
        if (who >> 60 == 1)
            if (const auto known = g_menu_part.find((u32)who); known != g_menu_part.end()) menu_part = known->second;
        const bool spread = g_title_now ? title_texture() : grid_texture(), blueprint = !g_title_now && blueprint_texture();
        size_t group = n % 6 ? n : 6;
        for (size_t at = 0; at < n; at += group) {
            NativeVertex *v = &g_frame.vertices[first + at];
            float x0 = v[0].x, x1 = v[0].x, s0 = v[0].s, s1 = v[0].s;
            for (size_t i = 1; i < group; i++) {
                if (v[i].x < x0) x0 = v[i].x, s0 = v[i].s;
                if (v[i].x > x1) x1 = v[i].x, s1 = v[i].s;
            }
            if (x1 - x0 < 0.01f) continue;
            const float per_x = (s1 - s0) / (x1 - x0);
            // The grid: across the screen, its s spread about the screen's middle (the cells square, more of them at the sides).
            // A blueprint, which the game moves every frame (tGlobalBackgroundAnimation::Tick, 0x249ae8: SetCenter along a cubic
            // from x 160..165 to 300..400 of 640, in 50 s, 47.6 by ps2.cpp): its quad where the game put it, as the wide screen stretches
            // it, and its s spread about the quad's own middle: the picture keeps its 4:3 size and its middle goes where the game's
            // goes, so its path runs over the whole wide screen (on 16:9 its right edge stops short of the screen's). Past its own
            // edges, its black (no repeat: set_draw_state). The user, 2026-11-27: tried "as 4:3" twice, then a path stretched to
            // the right edge (a jump in the middle of the screen), then "back from the left edge as the game means it".
            if (spread || blueprint) {
                const float s_mid = blueprint ? (s0 + s1) * 0.5f : s0 + (256.0f + ox - x0) * per_x;
                for (size_t i = 0; i < group; i++) v[i].s = s_mid + (v[i].s - s_mid) / f;
                continue;
            }
            if (x0 - ox <= 0.5f && x1 - ox >= 511.5f) continue;         // edge to edge: across the wide screen as well
            // by an edge of the screen, as its object's part says (the Help hint, the logo: pcmenu.cpp, mainmenu_parts), uncut
            if (menu_part >= 0.0f && menu_part <= 1.0f) {
                for (size_t i = 0; i < group; i++) v[i].x = ox + (v[i].x - ox) * f + menu_part * 512.0f * (1.0f - f);
                continue;
            }
            // the rest: in the middle as 4:3 has it, and cut at the block's edges (its s cut with it: a sprite's s goes with its x)
            const float per_narrow = per_x / f;
            for (size_t i = 0; i < group; i++) {
                const float x = ox + 256.0f + (v[i].x - ox - 256.0f) * f;
                const float cut = x < lo ? lo : x > hi ? hi : x;
                v[i].s += (cut - x) * per_narrow;
                v[i].x = cut;
            }
        }
        return;
    }
    if (layer && (g_carsel_now || g_tracksel_now) && grid_texture()) {
        size_t group = n % 6 ? n : 6;
        for (size_t at = 0; at < n; at += group) {
            NativeVertex *v = &g_frame.vertices[first + at];
            float x0 = v[0].x, x1 = v[0].x, s0 = v[0].s, s1 = v[0].s;
            for (size_t i = 1; i < group; i++) {
                if (v[i].x < x0) x0 = v[i].x, s0 = v[i].s;
                if (v[i].x > x1) x1 = v[i].x, s1 = v[i].s;
            }
            if (x1 - x0 < 0.5f) continue;
            const float per_x = (s1 - s0) / (x1 - x0), s_mid = s0 + (256.0f + ox - x0) * per_x;
            for (size_t i = 0; i < group; i++) v[i].s = s_mid + (v[i].s - s_mid) / f;
        }
        return;
    }
    // (the object's part, if the layout's table has one for it: a Flailer object's strip, with the HUD up)
    float part = -1.0f;
    if (layer && edges && who >> 60 == 1 && g_cfg.hud_anchors && !g_hud_part.empty())
        if (const auto known = g_hud_part.find((u32)who); known != g_hud_part.end()) {
            const NativeHudPart &p = known->second;
            const float x = owner->second.x;
            part = p.k;
            if (p.kind == 2 && p.ax != p.bx) {
                const float t = (x - p.ax) / (p.bx - p.ax);
                part = p.ak + (p.bk - p.ak) * (t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t);
            } else if (p.kind == 0 && std::fabs(x - p.x) > 0.01f) {
                part = p.k + hud_blend(p.mid + x - p.x) - hud_blend(p.mid);
                part = part < 0.0f ? 0.0f : part > 1.0f ? 1.0f : part;
            }
        }
    if (part < 0.0f && layer && (g_carsel_now || g_tracksel_now) && who >> 60 == 1)
        if (const auto known = g_menu_part.find((u32)who); known != g_menu_part.end()) part = known->second;
    // The car select's windows (pcmenu.cpp, carsel_parts: the transmission's and the handling's choice). The user, 2026-11-27, on
    // his pictures, after "across the whole width" and "10% off at each side, the title in the middle": "as 4:3 has them, in the
    // same proportion, sliding in from the right; the empty part from the screen's left edge to the window's the same per cent".
    // So the window's bands (part 2) keep the game's numbers: on the wide picture they are the same fractions of the screen as on
    // 4:3 (the window from 86 of 640, 13.4%, past the right edge, coming in from the right as the game moves it). Its texts, the
    // title (part 3) and the choices (part 4), keep their left ends at the game's fraction and their letters at the 4:3 size:
    // narrowed by f about their left end, which is where their first letters are drawn (a text comes a few letters a draw). The
    // selection's flash (part 5), the chosen row's copy the game blows up about the row's middle (ScaleAboutCenter moves its left
    // end), is narrowed about its row's left end: its row is the choice with the nearest middle, so it stays over it.
    float anchor = 0.0f;
    if (part >= 0.0f && n && who >> 60 == 1 && (g_carsel_now || g_tracksel_now)) {
        const NativeVertex *w = &g_frame.vertices[first];
        float a = w[0].x, b = a, ya = w[0].y, yb = ya;
        for (size_t i = 1; i < n; i++)
            a = std::min(a, w[i].x), b = std::max(b, w[i].x), ya = std::min(ya, w[i].y), yb = std::max(yb, w[i].y);
        a -= ox, b -= ox;
        auto now = g_span_now.try_emplace((u32)who, MenuSpan{a, b, ya, yb, part}).first;
        MenuSpan &sp = now->second;
        sp.x0 = std::min(sp.x0, a), sp.x1 = std::max(sp.x1, b), sp.y0 = std::min(sp.y0, ya), sp.y1 = std::max(sp.y1, yb);
        anchor = g_anchor_now.try_emplace((u32)who, a).first->second;
        // The selection's flash (part 5): the copy of the chosen row the game blows up about the row's middle, on whichever row is
        // chosen (a choice of a window, a row by the right edge, the lap count). It is placed as the text it copies: the text whose
        // middle, as the game draws it, is nearest the flash's (last frame's spans: across and, twice as much, up and down).
        if (part > 4.5f && part < 5.5f) {
            const auto own = g_span_last.find((u32)who);
            const float mx = own != g_span_last.end() ? (own->second.x0 + own->second.x1) * 0.5f : (a + b) * 0.5f;
            const float my = own != g_span_last.end() ? (own->second.y0 + own->second.y1) * 0.5f : (ya + yb) * 0.5f;
            float best = 1e9f;
            part = 0.5f;
            for (const auto &[obj, cs] : g_span_last) {
                if (obj == (u32)who || cs.part < 0.0f || (cs.part > 1.5f && cs.part < 2.5f) || cs.part > 4.5f) continue;
                const float d = std::fabs((cs.x0 + cs.x1) * 0.5f - mx) + 2.0f * std::fabs((cs.y0 + cs.y1) * 0.5f - my);
                if (d >= best) continue;
                best = d;
                part = cs.part;
                const auto drawn = g_anchor_now.find(obj);
                anchor = drawn != g_anchor_now.end() ? drawn->second : cs.x0;
            }
        }
    }
    size_t group = n % 6 ? n : 6;
    for (size_t at = 0; at < n; at += group) {
        NativeVertex *v = &g_frame.vertices[first + at];
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        for (size_t i = 1; i < group; i++) {
            x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y), y1 = std::max(y1, v[i].y);
        }
        x0 -= ox, x1 -= ox;
        if (part > 1.5f) {                              // a band as the game has it; a text narrowed about its left end
            if (part > 5.5f)                            // (6: a picture as 4:3 has it, in the middle: the track's)
                for (size_t i = 0; i < group; i++) v[i].x = ox + 256.0f + (v[i].x - ox - 256.0f) * f;
            else if (part > 2.5f)
                for (size_t i = 0; i < group; i++) v[i].x = ox + anchor + (v[i].x - ox - anchor) * f;
            continue;
        }
        if (dumping() && x1 - x0 >= 200)
            fprintf(g_hle_log, "dump wide quad target %u x %.1f..%.1f y %.1f..%.1f texture %08x %dx%d colour %02x%02x%02x%02x packet %08x%c", id, x0, x1, y0, y1, g_texture,
                    g_texture ? LH(g_texture + 0x24) : 0, g_texture ? LH(g_texture + 0x26) : 0, v[0].r, v[0].g, v[0].b, v[0].a, data, 10);
        // across the whole screen: a plain colour (a fade, a letterbox, a line) stays across the wide screen too; a picture keeps its shape
        if (x1 - x0 >= 400 && (!g_texture || LH(g_texture + 0x24) <= 64)) {
            // Left as it is, such a piece keeps its 4:3 numbers on the wide picture: its right end is at the right edge or past
            // it, and its left end as far in as 4:3 has it. A window over the race (a question of the pause menu, the screens
            // after a race) has its sheet, its red line and its white one so, from 73 of 512 on: with the title's bar now across
            // the whole picture (resolve_wide_2d, a band) they began a seventh of the way in (the user's picture, 2026-11-26:
            // "the backdrop with the white line must go to the end too"). The same band: from the left edge. Not with the HUD up.
            if (layer && !edges && x0 > 0.5f && x1 >= 508.0f) {
                const float to = std::max(512.0f, x1) / (x1 - x0);
                for (size_t i = 0; i < group; i++) v[i].x = ox + (v[i].x - ox - x0) * to;
            }
            continue;
        }
        // A sheet over the 2D layer from its left edge to its right one is a backdrop, whatever its texture: the film lines that darken
        // the picture under Busted, a ticket and the starting grid (NISOverlayManager's screen: three quads 0..512 of a 640x304 texture).
        // Narrowed like a picture it left the wide screen's sides lighter than its middle; a backdrop covers the wide screen too.
        // Not the replay's bar of buttons (REPLAYBOTTOM_NEW, 640 texels shown across the 512): it is the screen's controls, and
        // stretched over a wide picture its symbols and keys were a third wider and further apart than the places the pointer
        // presses them at, which go by the 4:3 block (the user, 2026-11-23: "the buttons' places do not match the mouse").
        // It is narrowed and centred with the rest of the replay's 2D.
        const bool replay_bar = g_texture && !strcmp((const char *)host(g_texture + 8), "REPLAYBOTTOM_NEW");
        if (layer && x0 <= 0.5f && x1 >= 511.5f && !replay_bar) continue;
        if (part >= 0.0f) {
            const float shift = part * 512.0f * (1.0f - f);
            for (size_t i = 0; i < group; i++) v[i].x = ox + (v[i].x - ox) * f + shift;
            continue;
        }
        if (layer) {
            u32 st[2];
            memcpy(st, &v[0].s, 8);
            g_wide_2d.push_back({(u32)(first + at), (u32)group, x0, x1, y0, y1, ox, data, g_texture ^ st[0] * 31 ^ st[1] * 131, edges, who, g_texture});
            continue;
        }
        float mid = (x0 + x1) / 2;                          // in the view (the sun, a spark): narrowed where it is
        for (size_t i = 0; i < group; i++) v[i].x = ox + mid + (v[i].x - ox - mid) * f;
    }
}

// Where the middle of a line goes. Standing still, by the part of the screen it is in. A line that moves (a message sliding in from an
// edge) would jump as its middle passes from one part to the next, so while it moves the two parts' places are blended over 64 pixels.
static float wide_place(float m, bool edges, bool moving, float f)
{
    const float centre = 256 + (m - 256) * f;
    if (!edges) return centre;
    const float left = m * f, right = 512 - (512 - m) * f;
    if (!moving) return m < 150 ? left : m > 352 ? right : centre;
    if (m < 118) return left;
    if (m < 182) return left + (centre - left) * (m - 118) / 64;
    if (m <= 320) return centre;
    if (m <= 384) return centre + (right - centre) * (m - 320) / 64;
    return right;
}

// What holds a piece of the HUD in its place (the user, 2026-11-25: "when the player gets the stars of a pursuit the table at
// the top left jerks and loses its place ... let us close the HUD's problems once and for all, this one and whatever others
// there may be"; the song's name at a race's start was the same kind of thing a day before).
//
// A piece's place across a wide picture is one number: x' = x * f + k * 512 * (1 - f), k 0 by the left edge, 0.5 in the
// middle, 1 by the right edge, and between them for what is on its way. That number was worked out anew in every frame, for
// every piece, from what happened to be drawn around it: the lines are found by what lies near what (below), so a thing
// passing by (a pursuit's star flying from the middle of the screen to its panel on the right) made one line of two for a
// few frames, the line's middle was somewhere else, and the pieces that had stood there all along were put by it: the list
// of racers went towards the middle and back.
//
// So the number is the game object's, kept from frame to frame (g_wide_held, by the Flailer object whose strip made the
// quad: g_packet_who, as the pictures between two frames know their objects):
//  - an object that stands where it stood keeps its number, whatever is drawn around it now. Standing: its span across is what
//    it was; or it is a text that got longer or shorter (as tall as it was, one end moved, or both apart: its middle by no
//    more than half the change of its width). NOT one that grows or shrinks, taller or lower as well as wider: the count
//    before a race, 3 2 1, comes in large and shrinks to its place with its left edge where it is, so the 1 was born with
//    its middle in the right part of the screen and, held to that, stayed by the right edge, far from the 2 (the user's
//    picture of the same evening: "the 1 is too far"). What changes its size is put anew in each frame until it rests;
//  - an object that is moving (both ends of its span went the same way since the frame before) is no part of the lines of what
//    stands, neither one of them nor a bridge between two; the moving ones make lines among themselves (a message of several
//    words slides in as one) and are put by their line's middle, with the parts' places blended, as a moving line always was.
//    When it comes to rest it keeps the number it arrived with;
//  - an object that is new (or was put somewhere else at once) gets its number from the lines, as before; in a line with
//    objects that stand and agree on theirs it takes theirs (a new row of the list, a new letter of a number), with ones that
//    disagree it goes by its own middle;
//  - an object whose pieces are in different parts of the screen (one strip's pieces far apart) has no number of its own: its
//    pieces go by the lines, as before. So does everything with no object (drawn outside the Flailer's strips).
// A text on a panel is taken into the panel's line only if most of the text's own span lies on the panel: a thing passing
// over a wide backdrop is not written on it.
// hp2.ini's hud_steady=0: every piece by the lines of each frame, as it was.
struct WideHeld {
    float lo, hi, top, bottom, k;           // the object's span a frame ago, across and down, and its number
    u32 frame;
    bool split;
    u8 rule;                                // how it got the number: 0 new (by the lines), 1 held, 2 moving, 3 split
    u32 told;                               // the frame speed.log was last told of it
};
static std::unordered_map<u64, WideHeld> g_wide_held;

static bool dumping();
static void resolve_wide_2d()
{
    if (g_wide_2d.empty()) return;
    const float f = native_narrow();
    const size_t n = g_wide_2d.size();
    const float room = 512.0f * (1.0f - f);
    const bool hold = g_cfg.hud_steady && room > 0.01f;
    // the objects of this frame: their spans, and which of them stand, which move
    struct Obj {
        float lo = 1e9f, hi = -1e9f, top = 1e9f, bottom = -1e9f, k = 0.5f, kmin = 1e9f, kmax = -1e9f;
        bool moving = false, standing = false, split = false;
        u32 tex = 0;                                                    // (for the log: its first quad's texture and line)
        int line = -1;
    };
    std::unordered_map<u64, Obj> objs;
    std::vector<Obj *> obj_of(n, nullptr);
    if (hold) {
        for (const Wide2D &q : g_wide_2d)
            if (q.who && q.edges) {
                Obj &o = objs[q.who];
                o.lo = std::min(o.lo, q.x0), o.hi = std::max(o.hi, q.x1);
                o.top = std::min(o.top, q.y0), o.bottom = std::max(o.bottom, q.y1);
                if (!o.tex) o.tex = q.tex;
            }
        for (size_t i = 0; i < n; i++)
            if (g_wide_2d[i].who && g_wide_2d[i].edges) obj_of[i] = &objs[g_wide_2d[i].who];
        for (auto &e : objs) {
            Obj &o = e.second;
            const auto was = g_wide_held.find(e.first);
            if (was == g_wide_held.end()) continue;
            const WideHeld &h = was->second;
            const float dlo = o.lo - h.lo, dhi = o.hi - h.hi;
            const bool same = std::fabs(dlo) <= 0.25f && std::fabs(dhi) <= 0.25f;
            const bool as_tall = std::fabs((o.bottom - o.top) - (h.bottom - h.top)) <= 0.5f;
            const bool text_changed = as_tall && std::fabs((o.lo + o.hi) - (h.lo + h.hi)) / 2 <= std::fabs((o.hi - o.lo) - (h.hi - h.lo)) / 2 + 0.5f;
            if (g_frame_no - h.frame <= 2 && std::fabs(dlo) > 0.25f && std::fabs(dhi) > 0.25f && (dlo > 0) == (dhi > 0)) o.moving = true;
            else if (!h.split && (same || text_changed)) o.standing = true, o.k = h.k;
        }
    }
    std::vector<char> mover(n, 0);
    for (size_t i = 0; i < n; i++) mover[i] = obj_of[i] && obj_of[i]->moving;
    // a letter's quad: the HUD's fonts are under 40 pixels a glyph, a message growing in can be larger for a moment
    auto letter = [](const Wide2D &q) { return q.x1 - q.x0 <= 64 && q.y1 - q.y0 <= 64; };
    std::vector<int> order(n), up(n);
    for (size_t i = 0; i < n; i++) order[i] = up[i] = (int)i;
    std::sort(order.begin(), order.end(), [](int a, int b) { return g_wide_2d[a].x0 < g_wide_2d[b].x0; });
    auto root = [&](int i) {
        while (up[i] != i) i = up[i] = up[up[i]];
        return i;
    };
    // letters within a word's gap of each other across, and on the same line (or touching the next): one line. The gap goes by the letters'
    // height, so that a large font's wider spaces are still spaces. Only letters make a line: a panel or a bar is no word of one. What
    // moves and what stands make no line together.
    for (size_t a = 0; a < n; a++) {
        const Wide2D &i = g_wide_2d[order[a]];
        if (!letter(i)) continue;
        for (size_t b = a + 1; b < n; b++) {
            const Wide2D &j = g_wide_2d[order[b]];
            if (j.x0 - i.x1 >= 64) break;
            if (!letter(j) || j.y0 > i.y1 + 4 || i.y0 > j.y1 + 4) continue;
            if (j.x0 - i.x1 >= std::max(32.0f, 0.9f * std::max(i.y1 - i.y0, j.y1 - j.y0))) continue;
            if (mover[order[a]] != mover[order[b]]) continue;
            up[root(order[b])] = root(order[a]);
        }
    }
    // A panel and what is written on it are one thing. A backdrop (a piece that is no letter) takes in every letter whose middle
    // lies on it, and with the letters their lines: the song's name as a race begins is four lines on a panel that fades out
    // far to the right, so the lines' middles were in the screen's left part and the panel's own in the middle one, and on a
    // wide picture the text went to the left edge while its panel stayed where 4:3 has it (the user's picture, 2026-11-25:
    // "the text is shifted"). The whole is placed by its letters, the panel with them. Not a sheet 400 wide or more: that is no
    // panel of one thing, and what lies on it keeps its own places. A letter of an object most of which is off the panel is
    // not written on it (above).
    for (size_t p = 0; p < n; p++) {
        const Wide2D &panel = g_wide_2d[p];
        if (letter(panel) || panel.x1 - panel.x0 >= 400) continue;
        for (size_t j = 0; j < n; j++) {
            const Wide2D &q = g_wide_2d[j];
            if (!letter(q) || mover[p] != mover[j]) continue;
            const float mx = (q.x0 + q.x1) / 2, my = (q.y0 + q.y1) / 2;
            if (mx < panel.x0 || mx > panel.x1 || my < panel.y0 || my > panel.y1) continue;
            if (const Obj *o = obj_of[j]) {
                const float on = std::min(o->hi, panel.x1) - std::max(o->lo, panel.x0);
                if (on < 0.75f * (o->hi - o->lo)) continue;
            }
            up[root((int)j)] = root((int)p);
        }
    }
    struct Line {
        float lo = 1e9f, hi = -1e9f, top = 1e9f;
        int count = 0, panels = 0;                                      // its letters; the backdrops they lie on
        u32 mark = 0;
        float mark_x = 1e9f;
        bool moving = false;
        int seniors = 0;                                                // standing objects in it: 0 none, 1 all of one number, 2 of several
        float senior_k = 0;
    };
    std::vector<Line> lines(n);
    for (size_t i = 0; i < n; i++) {
        const Wide2D &q = g_wide_2d[i];
        Line &l = lines[root((int)i)];
        if (const Obj *o = obj_of[i]; o && o->standing) {
            if (!l.seniors) l.seniors = 1, l.senior_k = o->k;
            else if (std::fabs(l.senior_k - o->k) > 0.01f) l.seniors = 2;
        }
        if (mover[i]) l.moving = true;
        if (!letter(q)) {
            l.panels++;                                                 // (placed by the letters, its own span is no part of theirs)
            continue;
        }
        l.lo = std::min(l.lo, q.x0), l.hi = std::max(l.hi, q.x1), l.top = std::min(l.top, q.y0);
        l.count++;
        if (q.x0 < l.mark_x) l.mark_x = q.x0, l.mark = q.mark;          // the line's first letter
    }
    // Does the line move? What has an object says so itself (above). The rest is known from one frame to the next by its first letter,
    // its length and its row; once seen moving it is a moving line for as long as it is there, so that it does not jump where it comes
    // to rest either.
    struct Seen {
        float mid;
        bool moving;
    };
    static std::unordered_map<u64, Seen> seen, now;
    now.clear();
    for (size_t i = 0; i < n; i++) {
        Line &l = lines[i];
        if (l.count < 2 || root((int)i) != (int)i) continue;
        const u64 key = (u64)l.mark << 32 | (u32)l.count << 8 | ((u32)(l.top / 64) & 255);
        const float mid = (l.lo + l.hi) / 2;
        auto was = seen.find(key);
        l.moving = l.moving || (was != seen.end() && (was->second.moving || std::fabs(was->second.mid - mid) > 0.25f));
        now[key] = {mid, l.moving};
    }
    seen.swap(now);
    // every quad's number by the lines of this frame
    std::vector<float> shift(n), middle(n);
    for (size_t i = 0; i < n; i++) {
        const Wide2D &q = g_wide_2d[i];
        const Line &l = lines[root((int)i)];
        const float mid = (q.x0 + q.x1) / 2;
        float whole = mid;
        if (l.count >= 2 || (l.count == 1 && l.panels)) {
            whole = (l.lo + l.hi) / 2;                                  // a line, or what is written on a panel and the panel itself
        } else {
            // a piece on its own: its strip's span, as the game's objects have it (a panel in several parts)
            auto spans = g_packet_spans.find(q.packet);
            if (spans != g_packet_spans.end())
                for (const StripSpan &sp : spans->second)
                    if (mid >= sp.x0 && mid <= sp.x1) whole = sp.whole;
        }
        middle[i] = whole;
        shift[i] = wide_place(whole, q.edges, l.moving, f) - whole * f;
        if (Obj *o = obj_of[i]) {
            const float k = shift[i] / room;
            o->kmin = std::min(o->kmin, k), o->kmax = std::max(o->kmax, k);
            if (o->line < 0) o->line = root((int)i);
        }
    }
    // the objects' own numbers
    if (hold) {
        // (a new object in a line with standing ones: all its lines' standing objects agree, or they do not)
        std::unordered_map<Obj *, int> agree;                           // 1 one number, 2 several
        std::unordered_map<Obj *, float> agreed;
        for (size_t i = 0; i < n; i++) {
            Obj *o = obj_of[i];
            if (!o || o->standing || o->moving) continue;
            const Line &l = lines[root((int)i)];
            if (!l.seniors) continue;
            int &a = agree[o];
            if (l.seniors == 2 || (a == 1 && std::fabs(agreed[o] - l.senior_k) > 0.01f)) a = 2;
            else if (!a) a = 1, agreed[o] = l.senior_k;
        }
        for (auto &e : objs) {
            Obj &o = e.second;
            if (!o.standing) {
                const auto a = agree.find(&o);
                if (o.kmax - o.kmin > 0.01f) o.split = true;            // (its pieces are in different lines, with different numbers)
                else if (a != agree.end() && a->second == 1) o.k = agreed[&o];
                else if (a != agree.end()) o.k = (wide_place((o.lo + o.hi) / 2, true, true, f) - (o.lo + o.hi) / 2 * f) / room;
                else o.k = o.kmin;
            }
            // speed.log: an object on the screen that was put somewhere else than a frame ago (the user, 2026-11-26, after a
            // word of a message came in at a wrong place and nobody had a picture of it: "yes, add it"). Its number changed by
            // more than 2 of the picture's 512 while it did not simply go on moving: what it is (the Flailer object's name,
            // a text's words, the texture), where it stood and stands in the game's 4:3 numbers, the numbers and how each was
            // come by, and the line it was put with. An object once in 20 frames, 600 lines a run.
            const u8 rule = o.split ? 3 : o.moving ? 2 : o.standing ? 1 : 0;
            u32 told = 0;
            if (const auto was = g_wide_held.find(e.first); was != g_wide_held.end()) {
                const WideHeld &h = was->second;
                told = h.told;
                static int lines_told;
                const float jump = (o.k - h.k) * room;
                if (!h.split && !o.split && g_frame_no - h.frame <= 2 && !(h.rule == 2 && rule == 2) && std::fabs(jump) > 2.0f &&
                    g_frame_no - h.told >= 20 && lines_told < 600) {
                    lines_told++;
                    told = g_frame_no;
                    static const char *const kRule[4] = {"new, by the lines", "held", "moving", "split"};
                    const u32 kind = (u32)(e.first >> 60), object = (u32)e.first;
                    char name[25] = "", words[41] = "";
                    if (kind == 1 && object >= 0x100000 && object < 0x2000000 - 160) {
                        for (int c = 0; c < 24; c++) {
                            const u8 ch = *host(object + 16 + (u32)c);
                            if (!ch) break;
                            name[c] = ch >= 32 && ch < 127 ? (char)ch : '?', name[c + 1] = 0;
                        }
                        if ((s8)*host(object + 40) == 1)
                            for (int c = 0; c < 40; c++) {
                                const u8 ch = *host(object + 100 + (u32)c);
                                if (!ch) break;
                                words[c] = ch >= 32 && ch < 127 ? (char)ch : '?', words[c + 1] = 0;
                            }
                    }
                    const Line *l = o.line >= 0 ? &lines[(size_t)o.line] : nullptr;
                    fprintf(stderr, "hud: frame %u: %s%s%s%s (texture %s) was put %.1f of 512 %s: x %.1f..%.1f -> %.1f..%.1f, y %.1f..%.1f -> %.1f..%.1f, "
                                    "number %.3f (%s) -> %.3f (%s), line of %d letters %.1f..%.1f%s%s, narrowed %.3f\n",
                            g_frame_no, kind == 2 ? "the track map" : name[0] ? name : "an object", words[0] ? " \"" : "", words, words[0] ? "\"" : "",
                            o.tex ? (const char *)host(o.tex + 8) : "-", std::fabs(jump), jump > 0 ? "to the right" : "to the left", h.lo, h.hi, o.lo, o.hi,
                            h.top, h.bottom, o.top, o.bottom, h.k, kRule[h.rule & 3], o.k, kRule[rule], l ? l->count : 0, l ? l->lo : 0.0f, l ? l->hi : 0.0f,
                            l && l->moving ? ", moving" : "", l && l->seniors ? (l->seniors == 1 ? ", with held ones of one number" : ", with held ones of several numbers") : "", f);
                }
            }
            g_wide_held[e.first] = {o.lo, o.hi, o.top, o.bottom, o.k, g_frame_no, o.split, rule, told};
        }
        if ((g_frame_no & 511) == 0)
            for (auto it = g_wide_held.begin(); it != g_wide_held.end();) it = g_frame_no - it->second.frame > 3600 ? g_wide_held.erase(it) : std::next(it);
    }
    // A band of a screen that is over the race (the windows after a race and the questions of the pause menu: a title's bar with
    // its red line, the sheet under the text): a backdrop that runs off the picture's right edge in 4:3. Narrowed to the
    // middle with the rest of the screen it began a long way in from the wide picture's left edge, and a title's bar, which
    // ends at the 4:3 edge, stopped short of the right one too (the user's pictures, 2026-11-25: "from edge to edge, with no
    // empty room on the left and on the right"). Such a band goes across the whole wide picture: from its left end at the
    // left edge to its right end where it was, or at the right edge. A band: every quad of one object (or of one packet,
    // where no object is known), none of them a letter's size, 200 across or more together, ending within 4 of the right
    // edge or past it. Not while the HUD is up: its parts keep to their edges. The texts on a band stay with the screen.
    struct Band {
        float lo = 1e9f, hi = -1e9f;
        bool plain = true;
    };
    std::unordered_map<u64, Band> bands;
    const auto band_of = [](const Wide2D &q) { return q.who ? q.who : (u64)q.packet | 1ull << 63; };
    for (const Wide2D &q : g_wide_2d) {
        if (q.edges) continue;
        Band &b = bands[band_of(q)];
        b.lo = std::min(b.lo, q.x0), b.hi = std::max(b.hi, q.x1);
        if (letter(q)) b.plain = false;
    }
    for (size_t i = 0; i < n; i++) {
        const Wide2D &q = g_wide_2d[i];
        const Line &l = lines[root((int)i)];
        const Obj *o = obj_of[i];
        const float s = o && !o->split ? o->k * room : shift[i];
        if (!q.edges) {
            const Band &b = bands[band_of(q)];
            // (not one that begins at the left edge: a sheet across the whole 4:3 picture that is narrowed on purpose, the
            // replay's bar of buttons, stays as it is)
            if (b.plain && b.lo > 0.5f && b.hi >= 508.0f && b.hi - b.lo >= 200.0f) {
                const float to = std::max(512.0f, b.hi) / (b.hi - b.lo);
                NativeVertex *v = &g_frame.vertices[q.first];
                for (u32 k = 0; k < q.count; k++) v[k].x = q.ox + (v[k].x - q.ox - b.lo) * to;
                if (dumping())
                    fprintf(g_hle_log, "dump 2D quad %zu x %.1f..%.1f y %.1f..%.1f a band %.1f..%.1f -> across the picture\n", i, q.x0, q.x1, q.y0, q.y1, b.lo, b.hi);
                continue;
            }
        }
        {   // TEMP HP2_HUDLOG=1: a piece of the top right corner that is not put by the right edge
            static const bool on = getenv("HP2_HUDLOG") != nullptr;
            static int told;
            static u32 last_frame;
            if (on && q.y0 < 90 && q.x0 > 352 && room - s > 2 && told < 200 && pc_racing()) {
                if (last_frame != g_frame_no) told++, last_frame = g_frame_no;
                fprintf(g_hle_log, "hudlog: frame %u quad x %.1f..%.1f y %.1f..%.1f line %.1f..%.1f of %d%s edges %d mode %u: middle %.1f, shift %.1f of %.1f%s%c", g_frame_no, q.x0, q.x1,
                        q.y0, q.y1, l.lo, l.hi, l.count, l.moving ? " moving" : "", q.edges, pc_input_mode(), middle[i], s, room,
                        !o ? "" : o->standing ? " (held)" : o->moving ? " (its object moves)" : " (new)", 10);
            }
        }
        NativeVertex *v = &g_frame.vertices[q.first];
        for (u32 k = 0; k < q.count; k++) v[k].x = q.ox + (v[k].x - q.ox) * f + s;
        if (dumping())
            fprintf(g_hle_log, "dump 2D quad %zu x %.1f..%.1f y %.1f..%.1f %s line %d of %d, %.1f..%.1f%s -> middle %.1f, shift %.1f%s\n", i, q.x0, q.x1, q.y0, q.y1,
                    letter(q) ? "letter" : "piece", root((int)i), l.count, l.lo, l.hi, l.moving ? " moving" : "", middle[i], s,
                    !o ? "" : o->standing ? " held" : o->moving ? " moving object" : o->split ? " split object" : " new object");
    }
    g_wide_2d.clear();
}

static s8 lod_k(u32 v)
{
    s32 k = sext(v, 12);
    return (s8)(k > 127 ? 127 : k < -127 ? -127 : k);       // past 7.9 levels is the last level anyway
}

// ---- the GPU's vertex cache: a strip's triangles are a function of its packet's bytes alone (unpack_strip reads nothing else), so a packet
// seen before is drawn from what the GPU already has, by indices; the bus carries 4 bytes a vertex instead of 32. Keyed by a 128-bit hash of
// the bytes. Emptied when it nears full, at a frame's start, and when a frame did not reach the GPU. HP2_NOVCACHE: none. HP2_VCACHECHECK:
// every hit made again and compared.
struct StripKey {
    u64 a, b;
    bool operator==(const StripKey &o) const { return a == o.a && b == o.b; }
};
struct StripKeyHash {
    size_t operator()(const StripKey &k) const { return (size_t)(k.a ^ k.b * 0x9E3779B97F4A7C15ull); }
};
struct CachedStrip {
    u32 base, count;
    u16 n;
    u8 min_a;                               // the least alpha of its vertices (native_frame_clips)
    u8 spare;
};
static_assert(sizeof(CachedStrip) == 12, "the cache's slot is 32 bytes");
// The cache's table: open addressing in one block, a slot 32 bytes, so a strip seen before costs one miss of the CPU's cache where the
// standard map cost two or three (a heavy frame asks for some 60 thousand strips). A slot is in use while its generation is the table's:
// emptying the cache is one increment.
struct StripSlot {
    StripKey key;
    CachedStrip strip;
    u32 generation;
};
static std::vector<StripSlot> g_strip_slots;
static u32 g_strip_generation = 1, g_strip_count;
static std::unordered_map<StripKey, std::vector<NativeVertex>, StripKeyHash> g_strip_check;
static u32 g_cache_top, g_cache_cap;
static u64 g_cache_hits, g_cache_misses, g_cache_flushes, g_cache_check_bad;
static const bool g_cache_off = getenv("HP2_NOVCACHE") != nullptr, g_cache_checking = getenv("HP2_VCACHECHECK") != nullptr;

static StripSlot *strip_slot(const StripKey &key)
{
    if (g_strip_slots.empty()) g_strip_slots.resize(1u << 17);
    const size_t mask = g_strip_slots.size() - 1;
    for (size_t i = StripKeyHash()(key) >> 20 & mask;; i = (i + 1) & mask) {
        StripSlot &s = g_strip_slots[i];
        if (s.generation != g_strip_generation || s.key == key) return &s;
    }
}

static const CachedStrip *strip_find(const StripKey &key)
{
    const StripSlot *s = strip_slot(key);
    return s->generation == g_strip_generation ? &s->strip : nullptr;
}

static void strip_put(const StripKey &key, const CachedStrip &strip)
{
    if ((g_strip_count + 1) * 2 > g_strip_slots.size()) {       // half full: twice the room, the strips put again
        std::vector<StripSlot> old(g_strip_slots.empty() ? (size_t)1 << 16 : g_strip_slots.size() * 2);
        old.swap(g_strip_slots);
        for (const StripSlot &o : old)
            if (o.generation == g_strip_generation) *strip_slot(o.key) = o;
    }
    StripSlot *s = strip_slot(key);
    if (s->generation != g_strip_generation) g_strip_count++;
    *s = {key, strip, g_strip_generation};
}

// The key: two 64-bit hashes of the packet's bytes, each of every word. Each goes in four lanes, a lane a word of every four, so the
// multiplications of a step do not wait for one another (a packet is a multiple of 16 bytes); the lanes meet at the end.
static inline u64 strip_mix_a(u64 h, u64 w)
{
    h = (h ^ w) * 0x9E3779B97F4A7C15ull;
    return h ^ h >> 29;
}
static inline u64 strip_mix_b(u64 h, u64 w)
{
    h = (h + w) * 0xBF58476D1CE4E5B9ull;
    return h ^ h >> 31;
}
static StripKey strip_key(u32 data, u32 qwords)
{
    const u8 *p = host(data);
    const size_t n = (size_t)qwords * 16;
    u64 a[4] = {0x9E3779B97F4A7C15ull ^ n, 0xD6E8FEB86659FD93ull, 0xA0761D6478BD642Full, 0xE7037ED1A0B428DBull};
    u64 b[4] = {0xC2B2AE3D27D4EB4Full + n, 0x8EBC6AF09C88C6E3ull, 0x589965CC75374CC3ull, 0x1D8E4E27C47D124Full};
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        u64 w[4];
        memcpy(w, p + i, 32);
        for (int k = 0; k < 4; k++) a[k] = strip_mix_a(a[k], w[k]), b[k] = strip_mix_b(b[k], w[k]);
    }
    if (i < n) {
        u64 w[2];
        memcpy(w, p + i, 16);
        for (int k = 0; k < 2; k++) a[k] = strip_mix_a(a[k], w[k]), b[k] = strip_mix_b(b[k], w[k]);
    }
    u64 ha = a[0], hb = b[0];
    for (int k = 1; k < 4; k++) ha = strip_mix_a(ha, a[k]), hb = strip_mix_b(hb, b[k]);
    return {ha, hb};
}

// A strip by its address. The key above costs a read of the whole packet, every frame, and a heavy frame has 40 MB of packets; but nearly
// all of them are the track's models, which nothing writes once they are loaded. So a packet whose key came out the same a few frames
// running has its pages watched (memwatch.h), the key made once more under the watch, and from then on, while the pages' generations
// stand, its place in the cache is taken from here by the address alone. One slot an address: a packet that shares its slot with
// another seen as often just goes the long way. HP2_NOMEMWATCH: all of them do.
struct alignas(64) StripSeen {              // one line of the CPU's cache
    u32 data, qwords;
    StripKey key;
    CachedStrip strip;
    u64 stamp;                              // memwatch_stamp when the key was made under the watch
    u32 generation;                         // the cache's, when strip was its
    u8 same;                                // frames running the packet gave this key
    bool fast;
};
static std::vector<StripSeen> g_strip_seen;
static u64 g_seen_hits;
static inline StripSeen *strip_seen(u32 data)
{
    if (g_strip_seen.empty()) g_strip_seen.resize(1u << 18);
    // by the address itself, 128 bytes a slot over the 32 MB: a model's strips lie one after another in memory, so their slots do in
    // the table, and the CPU's own read-ahead sees the run. Two strips in one 128 bytes share a slot (the long way for one of them)
    return &g_strip_seen[data >> 7 & ((1u << 18) - 1)];
}

// ---- the strips' triangles by indices (change 3, 2026-11-24) -------------------------------------------------------------------
// A strip of n vertices is up to n - 2 triangles, and the cache held each triangle's three vertices: 84 vertices of 32 bytes for a
// strip of 30, every vertex there about three times. A far view at the most detailed models had 13 million of them in the GPU's
// memory (430 MB) and gave the GPU 1.5 million vertices a frame to work on. Now the cache holds the strip's own vertices once and,
// apart, the triangles as indices: 4 bytes where a vertex's copy was 32, and the GPU works a vertex once however many triangles
// share it. The same triangles of the same vertices in the same order: the picture is the same by construction.
// The cache is one buffer of the GPU's still, counted in vertices (32 bytes, a "slot"). The vertices fill it from the bottom as
// before (g_cache_top). The indices take chunks from its top down (kIdxChunk slots each, 8 indices a slot) and fill a chunk upwards,
// so strips cached one after another have their indices one after another, and a draw's strips are still a few ranges (now of
// indices). A range's first is an index's place in the buffer read as 32-bit words from its start; an index is its vertex's slot.
// The indices go to the GPU the way the vertices do, as slots of the frame's "fresh" ones: the chunk being filled is kept here
// (g_idx_mirror) and the slots touched in a frame are sent whole at its end. A strip the cache has no room for (or the mirror's
// glass, which is never cached) goes into the frame's own vertices the same way: its vertices, then its indices in slots after them.
// HP2_GEOINDEX=0: every triangle's vertices, as before (and so with HP2_INDEXED=1, or on a GPU that takes no 32-bit index).
static const bool kGeoDefault = true;       // on since 2026-11-24: the five demos in step, 939 thousand strips read back the same
static const u32 kIdxChunk = 512;           // slots: 4096 indices
static bool g_geo;                          // this frame's strips are made that way (set between frames only: geo_frame)
static u32 g_idx_low;                       // the lowest slot the indices have taken; 0: none yet
static u32 g_idx_at, g_idx_end;             // the next index's place, and the chunk's end
static u32 g_idx_mirror[kIdxChunk * 8];
static u32 g_idx_dirty_lo, g_idx_dirty_hi;  // the chunk's indices not sent to the GPU yet

static u32 cache_used() { return g_cache_top + (g_idx_low ? g_cache_cap - g_idx_low : 0); }

// the chunk's indices written since the last time, as whole slots of the frame's fresh ones
static void idx_send()
{
    if (g_idx_dirty_hi <= g_idx_dirty_lo) return;
    const u32 chunk = g_idx_end - kIdxChunk * 8, slot_lo = g_idx_dirty_lo / 8, slots = (g_idx_dirty_hi + 7) / 8 - slot_lo;
    const size_t src = g_frame.fresh.size();
    g_frame.fresh.resize(src + slots);
    memcpy((void *)&g_frame.fresh[src], g_idx_mirror + (slot_lo * 8 - chunk), (size_t)slots * sizeof(NativeVertex));
    g_frame.fresh_runs.push_back({slot_lo, (u32)src, slots});
    g_idx_dirty_lo = g_idx_dirty_hi = 0;
}

// room in the cache for a strip of n vertices and count indices; a new chunk of indices is begun here when the one in use is full
static bool geo_room(u32 n, u32 count)
{
    const bool chunk = !g_idx_low || g_idx_at + count > g_idx_end;
    u32 low = g_idx_low ? g_idx_low : g_cache_cap;
    if (chunk) {
        if (low < kIdxChunk) return false;
        low -= kIdxChunk;
    }
    if (g_cache_top + n > low) return false;
    if (chunk) {
        idx_send();
        g_idx_low = low;
        g_idx_at = low * 8;
        g_idx_end = (low + kIdxChunk) * 8;
        memset(g_idx_mirror, 0, sizeof g_idx_mirror);
    }
    return true;
}

// HP2_GEOCHECK=1. The cache as the GPU is to have it, kept on this side: every frame's fresh slots are put into it the way the
// renderer's copy puts them (and must never write a slot that is in use with anything else), and every strip put into the cache
// or the frame's own vertices that frame is read back the way a draw reads it, index by index, against its triangles.
static const bool g_geo_check = getenv("HP2_GEOCHECK") != nullptr;
struct GeoPut {
    u32 base, count, data;
    NativeVertex tri[84];
};
static std::vector<NativeVertex> g_geo_copy;
static std::vector<u8> g_geo_set;           // a slot of the copy has been written since the cache was emptied
static std::vector<GeoPut> g_geo_puts;
static u64 g_geo_read, g_geo_bad, g_geo_over;

static void geo_check_frame()
{
    if (!g_geo_check || !g_geo) {
        g_geo_puts.clear();
        return;
    }
    if (g_geo_copy.size() != g_cache_cap) g_geo_copy.assign(g_cache_cap, NativeVertex{}), g_geo_set.assign(g_cache_cap, 0);
    for (const NativeFreshRun &r : g_frame.fresh_runs)
        for (u32 i = 0; i < r.count; i++) {
            const u32 slot = r.dst + i;
            if (slot >= g_cache_cap) {
                g_geo_over++;
                continue;
            }
            const NativeVertex &now = g_frame.fresh[r.src + i];
            // a slot written again: only the indices' last slot is, filled further, and what it had stays
            if (g_geo_set[slot]) {
                u32 was[8], is[8];
                memcpy(was, &g_geo_copy[slot], 32), memcpy(is, &now, 32);
                bool grown = slot >= g_idx_low && g_idx_low;
                for (int k = 0; k < 8 && grown; k++) grown = !was[k] || was[k] == is[k];
                if (!grown) g_geo_over++;
            }
            g_geo_copy[slot] = now;
            g_geo_set[slot] = 1;
        }
    const u32 dyn = g_frame.dyn_base, own = (u32)g_frame.vertices.size();
    const auto slot_of = [&](u32 slot) -> const NativeVertex * {
        if (slot < g_cache_cap && slot < dyn) return g_geo_set[slot] ? &g_geo_copy[slot] : nullptr;
        if (slot >= dyn && slot - dyn < own) return &g_frame.vertices[slot - dyn];
        return nullptr;
    };
    for (const GeoPut &put : g_geo_puts) {
        bool same = true;
        for (u32 k = 0; k < put.count && same; k++) {
            const u32 at = put.base + k;
            const NativeVertex *words = slot_of(at / 8);
            u32 index = 0;
            if (words) memcpy(&index, (const char *)words + (at % 8) * 4, 4);
            const NativeVertex *v = words ? slot_of(index) : nullptr;
            same = v && !memcmp(v, &put.tri[k], sizeof(NativeVertex));
        }
        g_geo_read++;
        if (!same && g_geo_bad++ < 10)
            fprintf(g_hle_log, "geocheck: a strip at %08x put at index %u (%u of them) does not read back as its triangles\n", put.data, put.base, put.count);
    }
    g_geo_puts.clear();
    if (g_frame_no % 600 == 0)
        fprintf(g_hle_log, "geocheck: %llu strips read back through their indices, %llu not the same; %llu slots written over\n", (unsigned long long)g_geo_read,
                (unsigned long long)g_geo_bad, (unsigned long long)g_geo_over),
            fflush(g_hle_log);
}

static void cache_flush()
{
    std::fill(g_geo_set.begin(), g_geo_set.end(), (u8)0);
    g_strip_generation++;
    g_strip_count = 0;
    g_strip_check.clear();
    g_cache_top = 0;
    g_idx_low = g_idx_at = g_idx_end = 0;
    g_idx_dirty_lo = g_idx_dirty_hi = 0;
    g_cache_flushes++;
}

// A strip looked up ahead of the list's reading (look_ahead): known, with its place in the cache, or not found that way.
struct StripAhead {
    CachedStrip strip;
    bool known;
};

static bool g_double_now;                   // 120 pictures a second: this frame is to be drawn twice (mid_frame)
static void mid_matrix(NativeDraw &d, u32 strip);
static uint16_t frame_cam();                // the scene's catalog: the draw's view's camera among the frame's (below pack_seen)
static bool g_cat_frame;                    // the renderer draws by the catalog (g_native_catalog as the frame began)
// The cars' parts in the catalog (2026-12-11, the user's "Да, делай": builds 2, 3 and 4 in one): a part of a car in the players'
// views, the mirror's or the reflections' says which car it is (NativeDraw::owner), and native_vk.cpp keeps it as a record whose
// DrawData has the frame's matrix and the halfway one, written once a frame, the picture's made of them on the card by the same sums
// as before (DrawData::mid 1). A wheel (its own turn between frames) stays as it was. HP2_CATCARS=0: as before.
static const bool g_cat_cars = !(getenv("HP2_CATCARS") && atoi(getenv("HP2_CATCARS")) == 0);
std::atomic<bool> g_native_catalog{false};
// the world's objects by the card (stuff_scenery_native, "the world's objects by the card"): the renderer has its pass (native_vk.cpp)
std::atomic<bool> g_native_objects{false};
static bool objects_on()
{
    static const bool off = (getenv("HP2_OBJECTS") && atoi(getenv("HP2_OBJECTS")) == 0) || getenv("HP2_STUFFCHECK");
    return !off;
}
static bool g_obj_frame;                    // this frame's world objects go by the card (native_end_frame)
static bool g_obj_lost;                     // a frame was not handed over (hand_over): its registry's new strips never reached the card
static u32 g_obj_proj_insts, g_obj_proj_jobs, g_obj_proj_strips, g_obj_proj_idx;      // what this frame's objects may take at most, so far
static u32 g_obj_proj_cone;                 // (stage 4's end) and their cone bits' words
// Stage 4's end (2026-12-11 23:45, the user's "а давай 4 и 7 одним махом"): the scenery's models the game's eModel::Render drew because
// of what it does before its test (stuff_scenery_native's step 1): their SetupRigidAnimation (the strips' matrix of this frame),
// SetupVertexAnimation (the frame's model), the back-face cone of BackfaceCullVisibleStrips (the port's of the game's test), and the
// objects whose matrix moved: all done by the port, the models the card's objects (or planned for the lists where the card cannot).
// HP2_OBJANIM=0: those models the game's eModel::Render's, as before
static bool objanim_on()
{
    static const bool off = (getenv("HP2_OBJANIM") && atoi(getenv("HP2_OBJANIM")) == 0) || getenv("HP2_STUFFCHECK");
    return !off;
}
static std::unordered_map<u64, u32> g_obj_bin_of;          // (texture, view, kind) -> this frame's bin
static const MidOwner *g_strip_owner;       // of the last draw of strips made
static void mid_direct(NativeDraw &d);
static int shadows_level();
static void shadow_caster();
static bool shadow_poly(u32 node, u32 one_data = 0, u32 one_qwords = 0);
static int shadow_car(Ctx &c, u32 info, const float pose[16], bool moves, const float move[16]);
static void shadow_frame();
static void shadow_end();
static void ao_end();
static void bloom_end();
static void prev_end();
static bool mid_particle_data(u32 data);
static bool port_sprites_emit(u32 data);
static void port_sprites_check(u32 from, u32 to);
static void port_sprites_frame();
static void mid_particles(size_t first_draw);

// The strips of a draw as ranges of the GPU's vertex buffer (NativeRange), not as indices made and sent every frame. HP2_INDEXED=1:
// the indices, as it was, for comparing.
static const bool g_ranged = getenv("HP2_INDEXED") == nullptr;

// ---- the player's side mirrors ------------------------------------------------------------------------------------------
// The user, 2026-11-24: "for the fun of it: the side mirrors of the driver's car show a small copy of the HUD's rear-view
// mirror; every car that has such a glass, the bonus ones too; where there is none, touch nothing; not on a split screen".
// The game makes one reflection: the rear-view mirror of the HUD, its own view of the world behind (target 7). A car's side
// mirrors are parts of their own, <CAR>_SIDE_MIRROR_LEFT / _RIGHT, on all 29 cars that can be driven, and one strip of each is
// the glass (mirror_glass.h, made from the car files by tools/recomp/make_mirror_glass.py, which says how it is told from the
// housing; checked on a sheet of all 58, work/nshots/mirrors). The glass has no picture laid out on it: the whole strip is one
// texel of the car's texture.
//
// Here that strip, of the first player's car in the player's own view, is drawn with the mirror's picture instead: as a draw of
// its own, its vertices' texture coordinates made from where each lies on the glass's plane, unlit and with no reflection
// pass (the strip's own flags are for the car's paint). The left mirror shows the picture's part about three quarters across,
// the right one about a quarter: the mirror's view looks backward, so the car's left is the picture's right; the HUD turns it
// round as it shows it, and the glass, seen from behind the car, takes it the same way. As tall as the picture, and as wide
// as the glass's own shape makes that.
//
// Only while the mirror's view is drawn (the frame before had draws of target 7: the HUD's mirror is on), with one player, and
// for a strip whose first vertex and count are a row of the table: a car bent by a crash, a car of a mod, another car's
// mirrors, the car in the mirror's own view or in the reflections' views are all left as they are. hp2.ini side_mirrors=0: off.
//
// The user, 2026-11-24, having seen it ("works fine in a race"): it goes by the Reflections setting, never at the PS2's, on at
// the others; the picture on the glass at a quarter of the mirror's resolution (first a half, then "let us try four times"),
// the HUD's own mirror as it is; the side mirrors aspheric, their outer third showing more ("the second variant, on the side
// ones only"); and the glass of the mirror inside the car, where a car has one as a plate of its own (side 0 in the table:
// four open cars), shows the picture's middle. All of that is native.frag's sample_glass (NativeDraw::tex_mode 128): the
// vertices carry the place on the glass (s: across it, -1 to 1 toward the car's left; t: the picture's own) and, as their
// colour, the glass's numbers (r the side, g the part's width, b its middle), and the shader makes the picture's place of them
// for every pixel: a glass has a dozen vertices, all on its outline, so a curve made at the vertices would be no curve.
//
// And the mirror's view is there before the HUD's mirror is (the user: "the glass is empty until the race starts, then it
// fills at once"): pcmenu.cpp keeps the mirror's camera on for the whole race (mirror_view_frame), and the HUD's own picture
// of it is not drawn while the game does not want it.
static bool g_rvm_now, g_rvm_was;           // the mirror's view has draws this frame; it had the frame before
struct GlassSeen {
    u32 qwords, generation;
    int row;                                // of kMirrorGlass, -1: not a glass
};
static std::unordered_map<u32, GlassSeen> g_glass_seen;        // by the strip's address: asked of the table once

static u32 owner_car(const MidOwner *o);    // the Car a car's nodes are of
static int glass_row(u32 data, u32 qwords)
{
    static thread_local u32 vu[VU_QUADS][4];
    memset(vu, 0, sizeof vu);
    if (!unpack_strip(data, qwords, vu)) return -1;
    const int n = (int)(vu[0][0] & 0xff);
    // (cars that share a mirror's shape have rows that are the same: the first is as good as the other)
    for (size_t i = 0; i < sizeof kMirrorGlass / sizeof kMirrorGlass[0]; i++) {
        const MirrorGlass &m = kMirrorGlass[i];
        if (m.n == n && m.first[0] == vu[2][0] && m.first[1] == vu[3][0] && m.first[2] == vu[4][0]) return (int)i;
    }
    return -1;
}

static const float kGlassCurve = 1.0f;     // native.frag's GLASS_CURVE
static bool g_pcar_now, g_pcar_was;         // the first player's car was drawn this frame; the frame before
bool native_player_car_drawn() { return g_pcar_was; }
static const MirrorGlass *mirror_glass_now(u32 data, u32 qwords)
{
    if (!g_cfg.side_mirrors || !g_cfg.reflections || !g_rvm_was || g_draw_target != 1 || !g_owner) return nullptr;
    const u32 pcar = owner_car(g_owner);
    if (!pcar || pcar != pc_player_car() || pc_two_player_race()) return nullptr;
    // What an address was found to be is kept while the car is being drawn: after a pause in that (another race is loaded, and
    // another car may lie at the same place) all is asked again. A strip found to be a glass is asked every time: two a frame.
    static u32 last_frame;
    if (g_frame_no - last_frame > 30) g_glass_seen.clear();
    last_frame = g_frame_no;
    auto it = g_glass_seen.find(data);
    if (it == g_glass_seen.end() || it->second.qwords != qwords || it->second.generation != g_strip_generation || it->second.row >= 0) {
        if (g_glass_seen.size() > 4096) g_glass_seen.clear();
        const int row = glass_row(data, qwords);
        static int told;
        if (row >= 0 && it == g_glass_seen.end() && told < 8)
            told++, fprintf(g_hle_log, "native: side mirrors: a glass of the player's car at %08x, row %d of the table\n", data, row);
        g_glass_seen[data] = GlassSeen{qwords, g_strip_generation, row};
        return row >= 0 ? &kMirrorGlass[row] : nullptr;
    }
    return nullptr;
}

// what g_clip was made of: the pack's quads and the local-world matrix, for the picture between two frames (mid_matrix)
static float g_now_p[16], g_now_q[8], g_now_l[16];

// ---- the clip matrix made later (change 4, 2026-11-24) ----------------------------------------------------------------------
// Every draw of strips has a clip matrix: the view's matrix pack times the draw's local-world matrix, scaled to the target. The
// game's thread made it as the draw began, several thousand products a frame (clip_now was 1.4 % of the thread's samples), though
// nothing on that thread reads it but the pictures between frames. So it now hands over what the matrix is made of: the draw keeps
// its local-world matrix where the product will be, and the number of the view's pack among the frame's (NativePack); the
// renderer's thread makes the product before it draws (native_frame_clips). The same function on the same numbers, on a thread
// that rounds the same way (ee_float_mode_here): the same matrix to the bit.
// Not at more than 60 pictures a second: the picture between needs the product at once (mid_matrix), and so do the shadows'
// casters, which ask clip_now themselves. HP2_CLIPLATER=0: made at once, as before. HP2_CLIPCHECK=1: made at once as well, and at
// the frame's end the two are compared.
static bool g_clip_made;                    // g_clip is the product of what g_now_p, g_now_q and g_now_l hold
static const bool g_clip_later = getenv("HP2_CLIPLATER") ? atoi(getenv("HP2_CLIPLATER")) != 0 : true;
static const bool g_clip_check = getenv("HP2_CLIPCHECK") != nullptr;
struct ClipKept {
    u32 draw;
    float clip[16];
};
static std::vector<ClipKept> g_clip_kept;
static u64 g_clip_laters, g_clip_checked, g_clip_bad;

// What a clip matrix is made of, read; the product not made. The view's pack is read again only when a list's node has named the
// target or the pack anew, or another list has begun (g_pack_stale): between two draws of a list it is most often only the
// local-world matrix that is another, and the pack's 96 bytes were read and compared with the frame's last for each of them.
static bool g_pack_stale = true;
static int g_pack_slot = -1;                // the pack's place among the frame's (frame_pack); -1: not looked for yet

static void clip_read()
{
    if (!g_clip_stale) return;
    g_clip_stale = false;
    g_clip_made = false;
    if (g_pack_stale || !g_state_keep) {
        g_pack_stale = false;
        g_pack_slot = -1;
        read_quads(g_pack, g_now_p, 4);
        read_quads(g_pack + 64, g_now_q, 2);
    }
    read_quads(g_local, g_now_l, 4);
}

static void clip_now()
{
    clip_read();
    if (g_clip_made) return;
    g_clip_made = true;
    clip_matrix_host(g_clip, g_now_p, g_now_q, g_now_l, LW(g_target + 0x1c) / 2, LW(g_target + 0x20) / 2, depth_scale(g_target));
}

// the view's pack as the frame's NativePack: the last one again while it is the same
static int frame_pack()
{
    if (g_pack_slot >= 0 && (size_t)g_pack_slot < g_frame.packs.size()) return g_pack_slot;
    NativePack k;
    memcpy(k.p, g_now_p, sizeof k.p);
    memcpy(k.q, g_now_q, sizeof k.q);
    k.half_w = (int)(LW(g_target + 0x1c) / 2);
    k.half_h = (int)(LW(g_target + 0x20) / 2);
    k.z_scale = depth_scale(g_target);
    if (!g_frame.packs.empty() && !memcmp(&g_frame.packs.back(), &k, sizeof k)) return g_pack_slot = (int)g_frame.packs.size() - 1;
    if (g_frame.packs.size() >= 65535) return -1;
    g_frame.packs.push_back(k);
    return g_pack_slot = (int)g_frame.packs.size() - 1;
}

// The alpha test left out where it can never fail (2026-12-04, the user's "проверь и если все ок - применяй на Optimized и 2Opt";
// Particles Advanced and Optimized (2Opt too, till its removal 2026-12-10), HP2_ATESTKEEP=1 keeps it everywhere). The game has it on (pass over 48) for nearly all of the
// world, and a pipeline whose shader can discard loses the card's early depth test: work/gpubench/atest_uhd630.txt, the same
// scenes 3-48 % faster without it on the UHD 630, the pictures the same to the byte. 70 % of the tracks' textures never go to 48.
// Left out only where native.frag's a8 cannot come to 48: an opaque draw of the game's strips (no port kinds, no lit 0x80, road 0x40,
// sphere map 0x100 or gloss 4: those make the vertex alpha in native.vert), a texture of the game's (not a picture of the renderer's,
// no glass, grid or showroom map), DECAL / HIGHLIGHT / HIGHLIGHT2 with the texture's least alpha 50 or more (a8 is the texel's, or
// more), MODULATE with the least texel times the least vertex alpha over 128 50 or more (any filter's texel and any point's
// colour between the corners are no less than the least of them; 50 against 48 for the float sums' last bits).
static bool atest_never(const NativeDraw &d)
{
    if (!d.alpha_test || d.blend != NB_OPAQUE || d.rt >= 0 || !d.tex || !d.indexed) return false;
    if (d.flags & (0xffff0000u | 0x80 | 0x40 | 0x100 | 4)) return false;
    if (d.tex_mode & (0x8000 | 128 | 64)) return false;
    if (d.tfx != 0) return d.tex_min_a >= 50;
    return (u32)d.tex_min_a * d.vmin_a >= 50u * 128u;
}

// The GS's depth test for the cars' blended layers (2026-12-15, the user's "метод расчета как на GS но на видеокарте"). The F50's
// scuffs (F50_SCUFFS) are the body's own triangles, their corners 1-2 float bits off the body's (work: scuffs_same_tol.py). The GS's
// Z is a whole number, so the two come out on the same number and the layer passes the body's GEQUAL; the card's float depth puts
// the layer a hair behind the body in 15-50 % of its pixels, other pixels at each turn of the camera (the flicker; offline, the
// car's GEOMETRY.geo: 0.1-0.4 % the GS's way). A car's blended draw that tests the depth and writes none, in the players' views
// (there depth 1 is 2^24 of the GS's Z, depth_scale 1): native_vk.cpp draws it with native.frag's GS_TIE, which passes it where
// the whole number of its depth is the body's or more. HP2_CARTIE=0: as before.
bool native_car_tie_on()
{
    static const bool on = !(getenv("HP2_CARTIE") && atoi(getenv("HP2_CARTIE")) == 0);
    return on;
}
uint32_t g_native_tie_marked;                       // the frame's draws so marked (native_vk.cpp's log line)

void native_frame_clips(NativeFrame &frame)
{
    static const bool atest_keep = getenv("HP2_ATESTKEEP") && atoi(getenv("HP2_ATESTKEEP")) != 0;
    if (!atest_keep && g_cfg.particles >= 1)          // Advanced too since 2026-12-04 05:08 (the user: "Примени ее и на Advanced")
        for (NativeDraw &d : frame.draws)
            if (atest_never(d)) d.alpha_test = false;
    // a car's blended layer by the GS's whole-number depth test (above native_frame_clips); not the port's own kinds (particles,
    // sprites, glyphs, MID_W, SHEET)
    g_native_tie_marked = 0;
    if (native_car_tie_on())
        for (NativeDraw &d : frame.draws)
            if (d.car && d.blend != NB_OPAQUE && d.depth_test && !d.depth_write && d.target >= 1 && d.target <= 4 &&
                !(d.flags & (0x10000u | 0x40000u | 0x80000u | 0x8000000u | 0x10000000u)))
                d.flags |= kTieFlag, g_native_tie_marked++;
    // Each draw's matrix of its own, on the workers and this thread at once in pieces of 256 draws (2026-12-03, the user's "use
    // the processor's cores"): the same sums in the same rounding (the workers' is the EE's, as this thread's: cores.cpp), so the
    // same matrices to the bit. HP2_CLIPJOBS=0: one after another here, as before.
    static const bool clip_jobs = !(getenv("HP2_CLIPJOBS") && atoi(getenv("HP2_CLIPJOBS")) == 0);
    auto one = [&](NativeDraw &d) {
        if (!d.clip_local) return;
        d.clip_local = false;
        if (d.pack >= frame.packs.size()) return;
        const NativePack &k = frame.packs[d.pack];
        float local[16];
        memcpy(local, d.clip, sizeof local);
        clip_matrix_host(d.clip, k.p, k.q, local, k.half_w, k.half_h, k.z_scale);
    };
    const size_t n = frame.draws.size(), piece = 256;
    if (clip_jobs && n > piece) {
        jobs_each((int)((n + piece - 1) / piece), [&](int i, int) {
            const size_t a = (size_t)i * piece, b = std::min(n, a + piece);
            for (size_t k = a; k < b; k++) one(frame.draws[k]);
        });
    } else {
        for (NativeDraw &d : frame.draws) one(d);
    }
    // a view's 3D moved across (NativeFrame::view_shift): x + shift * w in the clip matrix of each draw VU1 transformed (snap_x: the
    // 2D's are not), and in its halfway one; once a frame, a frame drawn again keeps it
    if (!frame.view_shifted && (frame.view_shift[1] != 0.0f || frame.view_shift[2] != 0.0f)) {
        frame.view_shifted = true;
        for (NativeDraw &d : frame.draws) {
            if (d.target < 1 || d.target > 2 || d.snap_x == 0.0f) continue;
            const float sh = frame.view_shift[d.target];
            if (sh == 0.0f) continue;
            for (int c = 0; c < 4; c++) d.clip[c * 4] += sh * d.clip[c * 4 + 3];
            if (d.has_mid)
                for (int c = 0; c < 4; c++) d.clip_mid[c * 4] += sh * d.clip_mid[c * 4 + 3];
        }
        // (stage 8) the cars' jobs with the stream's matrices (obj_marker): shifted as the stream's draws of their bin's view are
        for (const NativeObjJob &x : frame.obj_jobs) {
            if (!x.clip_at || x.bin >= frame.obj_bins.size()) continue;
            const NativeObjBin &b = frame.obj_bins[x.bin];
            if (!b.draw || b.draw > frame.draws.size()) continue;
            const NativeDraw &d = frame.draws[b.draw - 1];
            if (d.target < 1 || d.target > 2 || d.snap_x == 0.0f) continue;
            const float sh = frame.view_shift[d.target];
            if (sh == 0.0f) continue;
            for (const u32 at : {x.clip_at, x.clip_mid_at}) {
                if (!at || at > frame.locals.size()) continue;
                float *m = frame.locals[at - 1].m;
                for (int c = 0; c < 4; c++) m[c * 4] += sh * m[c * 4 + 3];
            }
        }
    }
}

// HP2_CLIPCHECK: the frame's draws left to the renderer, each against the matrix made at once when the draw began
static void clip_check_frame()
{
    for (const ClipKept &kept : g_clip_kept) {
        if (kept.draw >= g_frame.draws.size()) continue;
        const NativeDraw &d = g_frame.draws[kept.draw];
        float made[16] = {};
        bool same = d.clip_local && d.pack < g_frame.packs.size();
        if (same) {
            const NativePack &k = g_frame.packs[d.pack];
            clip_matrix_host(made, k.p, k.q, d.clip, k.half_w, k.half_h, k.z_scale);
            same = !memcmp(made, kept.clip, sizeof made);
        }
        g_clip_checked++;
        if (!same && g_clip_bad++ < 10) fprintf(g_hle_log, "clipcheck: draw %u of frame %u: the matrix made later is not the one made at once\n", kept.draw, g_frame_no);
    }
    g_clip_kept.clear();
    if (g_clip_check && g_frame_no % 600 == 0)
        fprintf(g_hle_log, "clipcheck: %llu matrices compared, %llu not the same; %llu left to the renderer so far, %zu packs this frame\n",
                (unsigned long long)g_clip_checked, (unsigned long long)g_clip_bad, (unsigned long long)g_clip_laters, g_frame.packs.size()),
            fflush(g_hle_log);
}

static u32 g_strip_last_base, g_strip_last_tris;      // add_strip's last: where its vertices are (HP2_DIRECTCHECK)

// A strip's draw: the one before it goes on with this strip, or a new one begins here (the last of g_frame.draws either way). tri: the
// strip's vertices where they were unpacked, for a frame's dump only.
static void strip_draw(u32 flags, u32 data, const NativeVertex *tri, u32 tri_n)
{
    update_light();
    const NativeDraw *prev = g_frame.draws.empty() ? nullptr : &g_frame.draws.back();
    if (g_clip_new || !prev || !prev->indexed || prev->flags != (u16)flags || prev->light != g_light || prev->target != (u8)g_draw_target ||
        g_owner != g_strip_owner) {
        g_strip_owner = g_owner;
        g_strip_flags = flags;
        NativeDraw d;
        int pack = -1;
        if (g_clip_later && !g_double_now) {
            clip_read();
            pack = frame_pack();
        }
        if (pack >= 0) {
            // the product is the renderer's thread's to make (native_frame_clips)
            memcpy(d.clip, g_now_l, sizeof d.clip);
            d.clip_local = true;
            d.pack = (uint16_t)pack;
            g_clip_laters++;
            if (g_clip_check) {
                clip_now();
                g_clip_kept.emplace_back();
                g_clip_kept.back().draw = (u32)g_frame.draws.size();
                memcpy(g_clip_kept.back().clip, g_clip, sizeof g_clip);
            }
        } else {
            clip_now();
            memcpy(d.clip, g_clip, sizeof d.clip);
        }
        note_view_pack(g_target_ptr, g_pack);
        d.has_mid = false;
        if (g_double_now) mid_matrix(d, data);
        d.first = g_ranged ? (u32)g_frame.ranges.size() : (u32)g_frame.indices.size();
        d.count = 0;
        d.indexed = true;
        d.ranges = 0;
        d.vmin_a = 255;                     // the strips' own below (add_strip, add_run)
        strip_state(d);
        if (dumping())
            fprintf(g_hle_log, "dump draw %zu target %u tex %s flags %x blend %d fix %g tfx %d atest %d zw %d light %d mode %u a %d mmag %d mmin %d levels %d\n",
                    g_frame.draws.size(), g_draw_target, g_texture ? (const char *)host(g_texture + 8) : "-", flags, d.blend, d.blend_fix, d.tfx, d.alpha_test,
                    d.depth_write, g_light, g_mode, tri_n ? tri[0].a : -1, g_texture ? LB(g_texture + 0x6f) : -1, g_texture ? LB(g_texture + 0x70) : -1,
                    d.tex ? d.tex->levels : 0);
        if (dumping() && g_light >= 0 && (flags & 0x100)) {      // the light a reflecting strip has: colours, ambient, material
            const NativeLight &l = g_frame.lights[g_light];
            float f[22][4];
            memcpy(f, l.q, sizeof f);
            fprintf(g_hle_log, "dump light %d frame %u vertex colour %d %d %d:", g_light, g_frame_no, tri_n ? tri[0].r : -1, tri_n ? tri[0].g : -1, tri_n ? tri[0].b : -1);
            for (int q : {0, 1, 2, 3, 18, 19, 20, 21}) fprintf(g_hle_log, " [%d] %.4g %.4g %.4g %.4g", q, f[q][0], f[q][1], f[q][2], f[q][3]);
            fputc(10, g_hle_log);
            if (g_light_mat) {                      // eLightMaterial: its head, then the frontend's and the race's data (20 floats each)
                const u32 m = g_light_mat - (LW(g_pc_ctx->r[28].w[0] - 21424) ? 256 : 192);
                fprintf(g_hle_log, "dump material %08x head", m);
                for (u32 i = 0; i < 8; i++) fprintf(g_hle_log, " %08x", LW(m + i * 4));
                for (u32 blk : {0x20u, 0x70u}) {
                    fprintf(g_hle_log, " | +%x:", blk);
                    for (u32 i = 0; i < 20; i++) fprintf(g_hle_log, " %.4g", *(float *)host(m + blk + i * 4));
                }
                fputc(10, g_hle_log);
            }
        }
        d.snap_x = (float)(LW(g_target_ptr + 0x1c) / 2);
        d.snap_y = (float)(LW(g_target_ptr + 0x20) / 2);
        if (g_draw_target == 7) g_rvm_now = true;
        // the scene's catalog (native_vk.cpp): a draw of the world's strips (no car's) in the players' views, the mirror's or the
        // reflections' has its camera and its local-world matrix apart; mid_resolve takes them off one that moved
        if (g_cat_frame && !g_owner && (g_draw_target == 1 || g_draw_target == 2 || (g_draw_target >= 7 && g_draw_target <= 13))) {
            if (const uint16_t cam = frame_cam()) {
                NativeMat m;
                memcpy(m.m, g_now_l, sizeof m.m);
                g_frame.locals.push_back(m);
                d.cam = cam;
                d.local = (uint32_t)g_frame.locals.size();
            }
        }
        if (g_cat_frame && g_cat_cars && g_owner && !d.spin &&
            (g_draw_target == 1 || g_draw_target == 2 || (g_draw_target >= 7 && g_draw_target <= 13)))
            d.owner = owner_car(g_owner);
        g_frame.draws.push_back(d);
        g_clip_new = false;
        if (g_owner) shadow_caster();
    }
}

// A strip's packet as VU1 had it: its own vertices (in), its triangles' corners as numbers among them (ix) and as vertices (tri).
// False: not a strip VU1 would draw (g_stat.bad). add_strip's, and the world's objects' (obj_cache_strip), 2026-12-11.
static bool strip_unpack(u32 data, u32 qwords, NativeVertex *in, u8 *ix, NativeVertex *tri, u32 &n, u32 &tri_n)
{
    static thread_local u32 vu[VU_QUADS][4];
    memset(vu, 0, sizeof vu);
    tri_n = n = 0;
    if (!unpack_strip(data, qwords, vu)) return false;
    n = vu[0][0] & 0xff;
    const u32 loops = vu[0][1] & 0xff;
    if (n < 3 || n > 30) return false;
    s8 k = lod_k(vu[1][1]);                 // VU1's "lq.y vf01y,1(vi12)", stored into TEX1's upper word
    for (u32 v = 0; v < n; v++) {
        u32 g = 2 + 3 * (v / 4), l = v % 4;
        memcpy(&in[v].x, &vu[g][l], 4);
        memcpy(&in[v].y, &vu[g + 1][l], 4);
        memcpy(&in[v].z, &vu[g + 2][l], 4);
        in[v].r = (u8)vu[52 + v][0];
        in[v].g = (u8)vu[52 + v][1];
        in[v].b = (u8)vu[52 + v][2];
        in[v].a = (u8)vu[52 + v][3];
        u32 ng = 92 + 3 * (v / 4);
        in[v].nx = (s8)vu[ng][l];
        in[v].ny = (s8)vu[ng + 1][l];
        in[v].nz = (s8)vu[ng + 2][l];
        in[v].k = k;
        in[v].w = 1;
        memcpy(&in[v].s, &vu[32 + (v >> 1)][v & 1 ? 3 : 0], 4);
        memcpy(&in[v].t, &vu[32 + (v >> 1)][v & 1 ? 2 : 1], 4);
    }
    bool adc[30];
    strip_adc(vu, loops, n, adc);
    u32 restart = 0;
    for (u32 v = 2; v < n; v++) {
        if (adc[v]) {
            restart = v;
            continue;
        }
        bool odd = (v - restart) & 1;
        ix[tri_n] = (u8)(v - 2), ix[tri_n + 1] = (u8)(odd ? v : v - 1), ix[tri_n + 2] = (u8)(odd ? v - 1 : v);
        tri[tri_n++] = in[v - 2];
        tri[tri_n++] = in[odd ? v : v - 1];
        tri[tri_n++] = in[odd ? v - 1 : v];
    }
    return true;
}

// A strip new to the cache, by indices (geo_room said there is room): its own vertices at the cache's top, its triangles' indices
// in the chunk; where its indices begin
static u32 geo_insert(const StripKey &key, const NativeVertex *in, u32 n, const u8 *ix, u32 tri_n, u8 sa)
{
    const u32 first = g_cache_top;
    g_cache_top += n;
    if (!g_frame.fresh_runs.empty() && g_frame.fresh_runs.back().dst + g_frame.fresh_runs.back().count == first)
        g_frame.fresh_runs.back().count += n;
    else
        g_frame.fresh_runs.push_back({first, (u32)g_frame.fresh.size(), n});
    g_frame.fresh.insert(g_frame.fresh.end(), in, in + n);
    const u32 base = g_idx_at;
    u32 *out = g_idx_mirror + (base - (g_idx_end - kIdxChunk * 8));
    for (u32 i = 0; i < tri_n; i++) out[i] = first + ix[i];
    if (g_idx_dirty_hi <= g_idx_dirty_lo) g_idx_dirty_lo = base;
    g_idx_at += tri_n;
    g_idx_dirty_hi = g_idx_at;
    strip_put(key, {base, tri_n, (u16)n, sa, 0});
    g_cache_misses++;
    return base;
}

static void add_strip(u32 data, u32 qwords, u32 flags, const StripAhead *ahead = nullptr)
{
    g_strip_last_tris = 0;
    // (a side mirror's glass of the player's car is not the cache's: its vertices get coordinates of their own, below)
    const MirrorGlass *const glass = mirror_glass_now(data, qwords);
    const bool caching = g_cache_cap && !g_cache_off && !glass;
    StripKey key = {};
    const CachedStrip *hit = nullptr;
    // Known ahead: the table by address is not asked again. (Its slot may have gone to another strip meanwhile, read earlier in this
    // list; the strip is then still in the cache under its key, at the same place, so what is drawn is the same either way.)
    const bool ahead_known = ahead && ahead->known && !glass;
    StripSeen *seen = caching && !ahead_known ? strip_seen(data) : nullptr;
    const bool known = ahead_known || (seen && seen->fast && seen->data == data && seen->qwords == qwords && seen->generation == g_strip_generation &&
                                       seen->stamp == memwatch_stamp(data, qwords * 16));
    if (ahead_known) {
        hit = &ahead->strip;
        g_seen_hits++;
        static const bool check = getenv("HP2_AHEADCHECK") != nullptr;
        if (check) {
            static u64 checked, bad;
            const CachedStrip *long_way = strip_find(strip_key(data, qwords));
            checked++;
            if (!long_way || long_way->base != hit->base || long_way->count != hit->count || long_way->n != hit->n)
                if (bad++ < 10) fprintf(g_hle_log, "aheadcheck: a strip at %08x (%u qwords) known ahead as %u+%u is %s the long way\n", data, qwords, hit->base, hit->count,
                                        long_way ? "another place" : "not in the cache");
            if (checked % 2000000 == 0) fprintf(g_hle_log, "aheadcheck: %llu strips known ahead checked the long way, %llu differ\n", (unsigned long long)checked, (unsigned long long)bad);
        }
    } else if (known) {
        key = seen->key;
        hit = &seen->strip;
        g_seen_hits++;
    } else if (caching) {
        key = strip_key(data, qwords);
        hit = strip_find(key);
    }
    NativeVertex tri[84];                   // 28 triangles at most
    NativeVertex in[30];                    // the strip's own vertices
    u8 ix[84];                              // and each triangle's corner as a number among them
    u32 tri_n = 0, n = 0;
    if ((!hit || g_cache_checking) && !strip_unpack(data, qwords, in, ix, tri, n, tri_n)) {
        g_stat.bad++;
        return;
    }
    if (hit && g_cache_checking) {
        const std::vector<NativeVertex> &was = g_strip_check[key];
        if (was.size() != tri_n || (tri_n && memcmp(was.data(), tri, tri_n * sizeof(NativeVertex)))) {
            if (g_cache_check_bad++ < 10)
                fprintf(g_hle_log, "native: vcachecheck: a strip at %08x (%u qwords) is not what the cache holds for its bytes\n", data, qwords);
        }
    }
    if (glass) {
        // the mirror's picture is half the 4:3 width by a seventh of the height: 14 / 3 wide for 1 tall
        const float wide = std::min(glass->half_w / glass->half_h * (3.0f / 14.0f), 0.9f);
        const float part = glass->side > 0 ? 0.75f : glass->side < 0 ? 0.25f : 0.5f;
        // a side mirror's outer third reaches further (sample_glass): by the curve times (2 / 3) squared of half the part
        const float reach = glass->side ? kGlassCurve * 4.0f / 9.0f : 0.0f;
        const float lo = 0.02f + wide / 2 * (1 + (glass->side < 0 ? reach : 0.0f)), hi = 0.98f - wide / 2 * (1 + (glass->side > 0 ? reach : 0.0f));
        const float middle = std::min(std::max(part, lo), std::max(lo, hi));
        const u8 r = glass->side > 0 ? 255 : glass->side < 0 ? 0 : 128;
        const u8 g = (u8)std::min(wide * 255.0f + 0.5f, 255.0f), b = (u8)(middle * 255.0f + 0.5f);
        const auto on_glass = [&](NativeVertex &v) {
            const float rx = v.x - glass->centre[0], ry = v.y - glass->centre[1], rz = v.z - glass->centre[2];
            const float up = (rx * glass->up[0] + ry * glass->up[1] + rz * glass->up[2]) / glass->half_h;
            v.s = (rx * glass->across[0] + ry * glass->across[1] + rz * glass->across[2]) / glass->half_w;
            v.t = 0.5f - up * 0.47f;
            v.r = r, v.g = g, v.b = b, v.a = g_cfg.reflections == 3 ? 64 : 128;      // a: 64 the picture at 1/8 (Optimized), else 1/4
        };
        for (u32 i = 0; i < tri_n; i++) on_glass(tri[i]);
        for (u32 i = 0; i < n; i++) on_glass(in[i]);
        flags = 0;                          // unlit, no reflection pass: the picture as it is
        g_clip_new = true;                  // a draw of its own
    }
    // the least alpha of the strip's vertices: its own, or the cache's for it
    u8 sa = 255;
    if (hit) sa = hit->min_a;
    else for (u32 i = 0; i < n; i++) sa = std::min(sa, in[i].a);
    strip_draw(flags, data, tri, tri_n);
    NativeDraw &d = g_frame.draws.back();
    d.vmin_a = std::min(d.vmin_a, sa);
    if (glass) {                            // the mirror's picture, laid on as it is (DECAL), opaque
        d.rt = NATIVE_RT_MIRROR;
        d.tex = nullptr;
        d.blend = NB_OPAQUE;
        d.blend_fix = -1;
        d.alpha_test = false;
        d.tfx = 1;
        d.lod_l = 0;
        d.tex_mode = 128;                   // native.frag: sample_glass
        d.scroll_s = d.scroll_t = 0;
        d.scroll_ds = d.scroll_dt = 0;
        g_clip_new = true;                  // and the strip after it starts another
    }
    u32 base;
    bool in_cache = false;
    if (hit) {
        in_cache = true;
        base = hit->base;
        tri_n = hit->count;
        n = hit->n;
        g_cache_hits++;
    } else if (g_geo && caching && geo_room(n, tri_n)) {
        // new to the cache, by indices: the strip's own vertices at the cache's top, the triangles' indices in the chunk
        base = geo_insert(key, in, n, ix, tri_n, sa);
        in_cache = true;
        if (g_cache_checking) g_strip_check[key].assign(tri, tri + tri_n);
    } else if (g_geo) {
        // no cache, or no room in it this frame: the frame's own vertices, the strip's and then its indices in slots of their own
        const u32 slots = (tri_n + 7) / 8;
        if (caching) g_frame.cache_short += n + slots;
        const u32 first = g_frame.dyn_base + (u32)g_frame.vertices.size();
        g_frame.vertices.insert(g_frame.vertices.end(), in, in + n);
        u32 words[88] = {};
        for (u32 i = 0; i < tri_n; i++) words[i] = first + ix[i];
        const size_t at = g_frame.vertices.size();
        g_frame.vertices.resize(at + slots);
        memcpy((void *)&g_frame.vertices[at], words, (size_t)slots * sizeof(NativeVertex));
        base = (g_frame.dyn_base + (u32)at) * 8;
    } else if (caching && g_cache_top + tri_n <= g_cache_cap) {
        // new to the cache: uploaded with this frame, a run with the strip before it if they follow each other
        in_cache = true;
        base = g_cache_top;
        g_cache_top += tri_n;
        if (!g_frame.fresh_runs.empty() && g_frame.fresh_runs.back().dst + g_frame.fresh_runs.back().count == base)
            g_frame.fresh_runs.back().count += tri_n;
        else
            g_frame.fresh_runs.push_back({base, (u32)g_frame.fresh.size(), tri_n});
        g_frame.fresh.insert(g_frame.fresh.end(), tri, tri + tri_n);
        strip_put(key, {base, tri_n, (u16)n, sa, 0});
        if (g_cache_checking) g_strip_check[key].assign(tri, tri + tri_n);
        g_cache_misses++;
    } else {
        // no cache, or no room in it this frame: the frame's own vertices
        if (caching) g_frame.cache_short += tri_n;
        base = g_frame.dyn_base + (u32)g_frame.vertices.size();
        g_frame.vertices.insert(g_frame.vertices.end(), tri, tri + tri_n);
    }
    if (g_geo_check && g_geo && !hit && g_geo_puts.size() < 200000) {
        g_geo_puts.emplace_back();
        GeoPut &put = g_geo_puts.back();
        put.base = base, put.count = tri_n, put.data = data;
        memcpy((void *)put.tri, tri, (size_t)tri_n * sizeof(NativeVertex));
    }
    // what the address is remembered by: the key that keeps coming out the same gets its pages watched
    if (seen && !known && in_cache) {
        const bool again = seen->data == data && seen->qwords == qwords && seen->key == key;
        seen->same = again ? (u8)std::min<u32>(seen->same + 1, 255) : 0;
        seen->data = data;
        seen->qwords = qwords;
        seen->key = key;
        seen->strip = {base, tri_n, (u16)n, sa, 0};
        seen->generation = g_strip_generation;
        seen->fast = false;
        if (seen->same >= 2 && memwatch_watch(data, qwords * 16)) {
            const u64 stamp = memwatch_stamp(data, qwords * 16);
            if (strip_key(data, qwords) == key) {
                seen->stamp = stamp;
                seen->fast = true;
            }
        }
    }
    if (g_phases_on) {      // TEMP (HP2_PHASES): how the strips of a draw lie in the vertex cache, for draws by ranges instead of indices
        static u64 strips, joined, draws, cached, verts, frame_at;
        static u32 last_end, last_draw = ~0u;
        const u32 this_draw = (u32)g_frame.draws.size();
        strips++;
        verts += tri_n;
        if (in_cache) cached++;
        if (this_draw == last_draw && d.count && base == last_end) joined++;
        if (!d.count) draws++;
        last_end = base + tri_n;
        last_draw = this_draw;
        if (g_frame_no - frame_at >= 900 && pc_racing()) {
            fprintf(g_hle_log, "ranges: %u frames: a frame has %llu strips in %llu draws, %llu vertices; %.1f %% of the strips are in the cache, %.1f %% follow the strip before "
                               "them in the cache: %llu ranges a frame, %.2f a draw\n",
                    (unsigned)(g_frame_no - frame_at), strips / 900, draws / 900, verts / 900, 100.0 * cached / strips, 100.0 * joined / strips,
                    (strips - joined) / 900, (double)(strips - joined) / (double)(draws ? draws : 1));
            strips = joined = draws = cached = verts = 0;
            frame_at = g_frame_no;
        }
    }
    if (g_ranged) {
        // the strip's vertices as a range of the GPU's buffer: one range with the strip before it when it lies right after it there
        NativeRange *last = d.ranges ? g_frame.ranges.p + g_frame.ranges.n - 1 : nullptr;
        if (last && last->first + last->count == base) {
            last->count += tri_n;
        } else {
            *g_frame.ranges.grow(1) = {base, tri_n};
            d.ranges++;
        }
    } else {   // the strip's indices, one after another: room first (not cleared), then a loop the compiler can do several at a time
        u32 *out = g_frame.indices.grow(tri_n);
        for (u32 i = 0; i < tri_n; i++) out[i] = base + i;
    }
    d.count += tri_n;
    g_frame.strip_vertices += tri_n;
    g_stat.tris += tri_n / 3;
    g_stat.strips++;
    g_stat.verts += n;
    g_strip_last_base = base;
    g_strip_last_tris = tri_n;
}

// ---- the direct output: a model's strips straight to the frame (2026-11-24) -----------------------------------------------------
// eModel::RenderStrips (render_strips_native, below) handed every strip to the lists as a node of its own, and the lists' reader
// (native_read_list) then asked of every node what add_strip asks: where the strip is in the GPU's vertex cache, and whether a new
// draw begins with it. For a strip known by its address (StripSeen) the first answer is there when the strip is handed out, and the
// second is the same for all the strips handed out one after another to one list with nothing between them. So such strips go out
// as a run: one node of the port's own kind (EDMA_RUN) in the list, where the strips' nodes would be, and here the run's ranges of
// the vertex cache, put together already. The reader makes the draw's decision once and appends the ranges.
// The frame is the same as before by construction. What the reader would have found is what the run holds, or the run is not used:
// each strip was known by its pages' generations when it was handed out (sum: of the very numbers memwatch_stamp gave then), and
// the reader makes that sum again; with another one, or another generation of the cache, the strips go through add_strip one by
// one, as before. A car's strips are never runs (the mirrors' glass, the shadows, the body that moves as one: all by the node), nor
// are alpha strips (a list each) or blended ones (copies in the frame's memory).
// HP2_DIRECT=0: none, every strip a node; =1: on. HP2_DIRECTCHECK=1: every run goes the long way and is compared with what it holds.
struct RunStrip {
    u32 data, qwords;
};
struct DirectRun {
    u32 range0, ranges;                     // g_run_ranges
    u32 strip0, strips;                     // g_run_strips
    u32 tris, verts;                        // the vertices drawn; the strips' own (the statistics)
    u32 generation;                         // the cache's
    u64 sum;                                // of the strips' pages' generations
    u8 min_a = 255;                         // the least alpha of the strips' vertices
};
static std::vector<DirectRun> g_runs;       // a frame's, emptied at its end
static std::vector<NativeRange> g_run_ranges;
static std::vector<RunStrip> g_run_strips;
static u64 g_direct_runs, g_direct_strips, g_direct_slow, g_direct_stale, g_direct_checked, g_direct_bad;
static const bool kDirectDefault = true;    // on since 2026-11-24: the five demos in step, 16.7 million runs the same the long way
static const bool g_direct_check = getenv("HP2_DIRECTCHECK") != nullptr;
static bool g_in_car_render, g_car_asked_plain;     // CarRenderInfo::Render is running (its hook, below)
static u32 g_car_now;                               // and whose it is (CarRenderInfo::pCar)

static bool direct_on()
{
    // not with what reads the lists as the game's (HP2_KEEPPACKETS) or holds the output against the game's own (HP2_RSCHECK)
    static const bool on = (getenv("HP2_DIRECT") ? atoi(getenv("HP2_DIRECT")) != 0 : kDirectDefault) && g_ranged && !g_cache_off && !g_cache_checking &&
                           !getenv("HP2_KEEPPACKETS") && !getenv("HP2_RSCHECK");
    return on && g_cache_cap;
}

// a run's node of a list, read
static void add_run(const DirectRun &r, u32 flags)
{
    const RunStrip *strips = &g_run_strips[r.strip0];
    const NativeRange *in = &g_run_ranges[r.range0];
    u64 sum = 0;
    for (u32 i = 0; i < r.strips; i++) {
        const u64 stamp = memwatch_stamp(strips[i].data, strips[i].qwords * 16);
        sum += (stamp >> 32) + (u32)stamp;
    }
    const bool stands = sum == r.sum && r.generation == g_strip_generation;
    if (!stands || g_direct_check) {
        // the long way, a strip at a time; and with the run still standing it must come to what the run holds
        if (!stands) g_direct_slow++;
        bool same = true;
        u32 at = 0, used = 0, tris = 0;
        for (u32 i = 0; i < r.strips; i++) {
            const size_t draws = g_frame.draws.size();
            add_strip(strips[i].data, strips[i].qwords, flags);
            if (i && g_frame.draws.size() != draws) same = false;       // a new draw inside the run
            if (at < r.ranges && used == in[at].count) at++, used = 0;
            if (at >= r.ranges || in[at].first + used != g_strip_last_base) same = false;
            used += g_strip_last_tris;
            tris += g_strip_last_tris;
        }
        if (stands) {
            g_direct_checked++;
            if (!same || tris != r.tris || at + 1 != r.ranges || used != in[at].count)
                if (g_direct_bad++ < 10)
                    fprintf(g_hle_log, "directcheck: a run of %u strips from %08x (%u ranges, %u vertices) is not what the long way gives (%u vertices)\n", r.strips,
                            strips[0].data, r.ranges, r.tris, tris);
            if (g_direct_checked % 500000 == 0)
                fprintf(g_hle_log, "directcheck: %llu runs gone the long way too, %llu not the same\n", (unsigned long long)g_direct_checked, (unsigned long long)g_direct_bad),
                    fflush(g_hle_log);
        }
        return;
    }
    strip_draw(flags, strips[0].data, nullptr, 0);
    NativeDraw &d = g_frame.draws.back();
    d.vmin_a = std::min(d.vmin_a, r.min_a);
    u32 k = 0;
    if (d.ranges) {         // one range with the draw's last where the run begins right after it
        NativeRange &last = g_frame.ranges.p[g_frame.ranges.n - 1];
        if (last.first + last.count == in[0].first) last.count += in[0].count, k = 1;
    }
    if (k < r.ranges) {
        memcpy(g_frame.ranges.grow(r.ranges - k), in + k, (size_t)(r.ranges - k) * sizeof(NativeRange));
        d.ranges += r.ranges - k;
    }
    d.count += r.tris;
    g_frame.strip_vertices += r.tris;
    g_stat.tris += r.tris / 3;
    g_stat.strips += r.strips;
    g_stat.verts += r.verts;
    g_cache_hits += r.strips;
    g_seen_hits += r.strips;
}

// ---- the lists -------------------------------------------------------------------------------
enum { EDMA_STRIP = 0, EDMA_SETTARGET = 1, EDMA_LIGHTMATERIAL = 2, EDMA_LIGHTCONTEXT = 3, EDMA_DIRECT = 4, EDMA_POLY3D = 5,
       EDMA_SET_MATRIX_PACK = 9, EDMA_SET_LOCAL_WORLD = 12,
       EDMA_RUN = 14,       // the port's own (the direct output, above): +6 the strips' parameter, +8 their number, +10 the frame, +12 the run
       EDMA_OBJECTS = 15 }; // the port's own (the world's objects by the card, obj_marker): +10 the frame, +12 the bin

static const bool g_native_stats = getenv("HP2_NATIVESTATS") != nullptr;
static u32 g_nodes_seen[16], g_prims_seen[8];
static struct { u64 strips, direct; u32 pack, target; } g_by_target[16];

// the main view: anything else (env map views, shadows, the mirror) comes with later steps
static const u32 MAIN_TARGET = 1;           // TARGET_PLAYER1
static bool main_target()
{
    if (!g_target) return false;
    u32 id = LW(g_target);
    // the 2D layer, the player's view with its halves, its mirror, the six envmap views
    return id <= 4 || id == 6 || id == 7 || (id >= 8 && id <= 13);
}

// ---- GIF packets: what ePoly::Render, eAttachDirectData and the 2D layer send -----------------
// PACKED tags with the registers the game uses, screen space. Depth is the Z buffer's over 2^24, as a strip's.
// XYOFFSET comes out of the target's register block (DrawContextData, A+D pairs).
static void target_offset(u32 target, u32 mode, float &ox, float &oy)
{
    ox = 2048 - (float)LW(target + 0x1c) / 2;
    oy = 2048 - (float)LW(target + 0x20) / 2;
    u32 block = LW(target + 0x7c + (mode & 3) * 4);
    if (!block) return;
    for (u32 q = 1; q < 14; q++)
        if (LB(block + q * 16 + 8) == 0x18) {
            u32 v = LW(block + q * 16);
            ox = (v & 0xffff) / 16.0f;
            oy = LH(block + q * 16 + 4) / 16.0f;
            // The register places the target in the GS's frame: Player 2's view is the lower half of it (its scissor starts at line
            // 224, its offset is 224 lines less than Player 1's), and a packet's vertices are places in the frame. The draw's box is
            // the target's own (NativeDraw::view), so the target's corner comes off. Without this every packet of Player 2's view
            // was drawn below it and cut away: no smoke, sparks, rockets or sun for the second player (a tester's report of 0.13).
            ox += (float)(s32)LW(target + 0x14);
            oy += (float)(s32)LW(target + 0x18);
            return;
        }
}

// HP2_NATIVEDUMP=<frame>: that frame's 2D packets and POLY3D, for what does not line up with the old path
static std::atomic<u32> g_dump_at{~0u};
void native_dump_next()
{
    g_dump_at = g_frame_no + 2;
    fprintf(g_hle_log, "native: F11, dumping frame %u\n", g_frame_no + 2);
}
bool native_dumping_now() { return g_dump_at == g_frame_no; }
static bool dumping_now();
// asked for at every new draw: the answer is a frame's, made once for it
static bool dumping()
{
    static u32 frame = ~0u;
    static bool now;
    if (frame != g_frame_no) frame = g_frame_no, now = dumping_now();
    return now;
}
static bool dumping_now()
{
    static const int at = getenv("HP2_NATIVEDUMP") ? atoi(getenv("HP2_NATIVEDUMP")) : -1;
    // HP2_NATIVEDUMPEVERY=<n>[,<from>]: every n-th frame from that one on
    static const char *every_env = getenv("HP2_NATIVEDUMPEVERY");
    static const int every = every_env ? atoi(every_env) : 0, from = every_env && strchr(every_env, ',') ? atoi(strchr(every_env, ',') + 1) : 0;
    if (every > 0 && (int)g_frame_no >= from && g_frame_no % every == 0) return true;
    return (at >= 0 && (int)g_frame_no == at) || g_dump_at == g_frame_no;
}

// What add_direct does with a packet's draws once its GIF loop made them (the 2D's rules: the trail's quads, the rectangles, the
// mirror's trim, the menus' grid, the hints' icons, the running line, the wide picture, the HUD's owners, pictures between frames);
// key is the packet's (its address: the tags HOOK_AddData made under it)
static void direct_rules(u32 data, u32 first_vertex, size_t first_draw, float ox, float oy, float w, float h)
{
    // The trail at a boost (DisplayRadialBlur 0x10f280, DisplayBlendPrevious 0x10f4f0) places its quads by the target's rect as if
    // the target stood at 0, 0: a split screen's player 2 (0, 224, 512, 224) had them at lines 224 to 448 of a view 224 high, all
    // under it and cut away, and the last frame's texels from line 224.5 back to 223.5 (its far corner by the view's size alone),
    // one line stretched (the user, 2026-12-11: no trail for the second player; the speed.log of his split screen). A view at 0, 0
    // (one player, player 1) is as it was. Such a quad that lies past its target by the target's own place goes back by it, and
    // the last frame's quad reads what lies under it: each vertex's texel its place in the target, the target's place added.
    const u32 radial_tex = LW(g_pc_ctx->r[28].w[0] - 25124);           // pTextureInfoRadialBlur
    if (g_texture && (g_texture == g_prev_texture || g_texture == radial_tex) && w > 0 && h > 0 && first_vertex < g_frame.vertices.size()) {
        const float tx = (float)(s32)LW(g_target + 0x14), ty = (float)(s32)LW(g_target + 0x18);
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (size_t i = first_vertex; i < g_frame.vertices.size(); i++) {
            const NativeVertex &v = g_frame.vertices[i];
            x0 = std::min(x0, v.x - ox), x1 = std::max(x1, v.x - ox), y0 = std::min(y0, v.y - oy), y1 = std::max(y1, v.y - oy);
        }
        const float dx = tx > 0 && x0 >= tx - 1 && x1 > w + 1 ? tx : 0, dy = ty > 0 && y0 >= ty - 1 && y1 > h + 1 ? ty : 0;
        for (size_t i = first_vertex; i < g_frame.vertices.size(); i++) g_frame.vertices[i].x -= dx, g_frame.vertices[i].y -= dy;
        const float pw = g_prev_target ? (float)LW(g_prev_target + 0x1c) : 0, ph = g_prev_target ? (float)LW(g_prev_target + 0x20) : 0;
        if (g_texture == g_prev_texture && pw > 0 && ph > 0)
            for (size_t i = first_vertex; i < g_frame.vertices.size(); i++) {
                NativeVertex &v = g_frame.vertices[i];
                v.s = (tx + v.x - ox) / pw;         // (as the packet's own S / Q, scale_s: the texel over the target's size)
                v.t = (ty + v.y - oy) / ph;
            }
    }
    if (pc_fixes()) {
        rect_quads(first_vertex, first_draw);
        if (g_texture && g_texture == g_rvm_texture && LW(g_target) != 7) trim_mirror(first_vertex);
    }
    // The main menu's grid a little quieter (the user, 2026-11-27, on its picture: "a touch more muted, as on the car select
    // screen"). Its quad's alpha is 0x64 there, where the car select's grid fades from 0x3C to nothing: its vertices' alpha taken
    // to 65 % of the game's, wide or not.
    if (g_wide_menu_now && grid_texture())
        for (size_t i = first_vertex; i < g_frame.vertices.size(); i++)
            g_frame.vertices[i].a = (u8)(g_frame.vertices[i].a * 0.65f + 0.5f);
    // A hint under the pointer whose icon is a letter of its own text (pcmenu.cpp, the results screens' Previous and Next): the word
    // in the highlight's colour, its key's cap in the hint's own, as Back's and Help's icons, objects of their own, stay. A packet
    // is one texture (AttachTextureEnvDirect), the icons' BUTTONSOUT; its object is the strip's (g_packet_who). Its alpha as it is.
    // And the key's cap of those two hints to the middle of their word's line (the user, 2026-12-01: "align the lines of text and the
    // icons so that they are nicely in the middle"): the cap stood 5 to 6 pixels of 1080 below the capitals' middle, on his picture
    // (the cap 275..322, "Next" 278..308), 2.5 of the 480 the layout has. Told by the object itself, a text (+40 type 1) whose
    // LanguageID (+96) is Previous's or Next's, 200150 / 200151: nothing to forget when its file goes.
    if (g_texture && g_target_ptr && !strcmp((const char *)host(g_texture + 8), "BUTTONSOUT"))
        if (const auto who = g_packet_who.find(data); who != g_packet_who.end() && who->second.group >> 60 == 1) {
            const u32 o = (u32)who->second.group;
            // An icon as wide as its scale says, not by its square. RenderCharacter (0x141a98) makes a glyph's width ScaleX * w * ScaleX
            // (0x141b58, again 0x141b9c) and its height ScaleY * h, so a text scaled up had its icons that much wider than tall: on
            // Configuration's rows (scale about 1.32) the round buttons came out ovals 1.32 wide, the disc's and the port's pictures
            // alike (the user, 2026-12-12: "I do not like that they stretch in width"). Each icon's quad narrowed about its own middle
            // by the second ScaleX: the pen still moves by the game's advance, so it stands where it did and the words do not move.
            // The icons' sheet only: the letters' rectangles are the game's own measure and stay as it draws them.
            if (pc_fixes() && (s8)LB(o + 40) == 1) {
                float sx;
                const u32 bits = LW(o + 56);
                memcpy(&sx, &bits, 4);
                const size_t n = g_frame.vertices.size() - first_vertex;
                if (sx > 0.01f && std::fabs(sx - 1.0f) > 0.001f && n && n % 6 == 0)
                    for (size_t at = first_vertex; at < g_frame.vertices.size(); at += 6) {
                        NativeVertex *v = &g_frame.vertices[at];
                        float x0 = v[0].x, x1 = v[0].x;
                        for (int i = 1; i < 6; i++) x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x);
                        const float mid = (x0 + x1) * 0.5f;
                        for (int i = 0; i < 6; i++) v[i].x = mid + (v[i].x - mid) / sx;
                    }
            }
            if (const auto ic = g_icon_colour.find(o); ic != g_icon_colour.end())
                for (size_t i = first_vertex; i < g_frame.vertices.size(); i++) {
                    NativeVertex &v = g_frame.vertices[i];
                    v.r = (u8)ic->second, v.g = (u8)(ic->second >> 8), v.b = (u8)(ic->second >> 16);
                }
#ifdef HP2_DEBUGCAM
            bool pc_photo_hint_object(u32 o);           // Photo Mode's hints (pcmenu.cpp), made as Next is
            if ((s8)LB(o + 40) == 1 && (LW(o + 96) == 200150 || LW(o + 96) == 200151 || pc_photo_hint_object(o))) {
#else
            if ((s8)LB(o + 40) == 1 && (LW(o + 96) == 200150 || LW(o + 96) == 200151)) {
#endif
                const float raise = 2.5f * (float)(s32)LW(g_target_ptr + 0x20) / 480.0f;
                for (size_t i = first_vertex; i < g_frame.vertices.size(); i++) g_frame.vertices[i].y -= raise;
            }
        }
    run_line_move(data, first_vertex, first_draw, ox);  // a running line of the menus: moved and cut as one piece, before the wide picture narrows it
    if (g_frame.wide) unstretch_2d(first_vertex, data, ox);
    if (const u32 id = LW(g_target); id == 0 || id == 3) {          // the 2D layer: whose the packet is (hud_between)
        auto who = g_packet_who.find(data);
        if (who != g_packet_who.end()) {
            for (size_t i = first_draw; i < g_frame.draws.size(); i++)
                g_hud_draws.push_back({(u32)i, who->second.group, who->second.index * 16 + (u32)std::min<size_t>(i - first_draw, 15), g_texture});
        } else {
            static const bool audit = getenv("HP2_HUDAUDIT") != nullptr;
            if (audit && g_frame.draws.size() > first_draw) g_hud_strangers[g_texture ? (const char *)host(g_texture + 8) : "(no texture)"]++;
            if (g_double_now && g_cfg.hud_smooth && g_frame.draws.size() > first_draw) still60(S60_NO_OWNER, g_texture, (u32)(g_frame.draws.size() - first_draw));
        }
    }
    {   // TEMP: HP2_MIRRORFXLOG=1, the particles in the mirror
        static const bool on = getenv("HP2_MIRRORFXLOG") != nullptr;
        if ((on || dumping()) && LW(g_target) == 7 && g_texture && strncmp((const char *)host(g_texture + 8), "RVM", 3)) {
            size_t n = g_frame.vertices.size() - first_vertex;
            float best = 0, z0 = 1e30f, z1 = -1e30f, cover = 0;
            for (size_t at = 0; at + 6 <= n; at += 6) {
                const NativeVertex *v = &g_frame.vertices[first_vertex + at];
                float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
                for (int i = 0; i < 6; i++) {
                    x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x), y0 = std::min(y0, v[i].y), y1 = std::max(y1, v[i].y);
                    z0 = std::min(z0, v[i].z), z1 = std::max(z1, v[i].z);
                }
                float cx0 = std::max(x0 - ox, 0.0f), cx1 = std::min(x1 - ox, w), cy0 = std::max(y0 - oy, 0.0f), cy1 = std::min(y1 - oy, h);
                float f = cx1 > cx0 && cy1 > cy0 ? (cx1 - cx0) * (cy1 - cy0) / (w * h) : 0;
                best = std::max(best, f);
                cover += f;
            }
            fprintf(g_hle_log, "mfx: frame %u %s sprites %zu biggest %.2f of the mirror, sum %.2f, z %g..%g, alpha %d\n", g_frame_no,
                    (const char *)host(g_texture + 8), n / 6, best, cover, z0, z1, n ? g_frame.vertices[first_vertex].a : -1);
        }
    }
    if (g_double_now) {
        if (mid_particle_data(data)) mid_particles(first_draw);
        else
            for (size_t i = first_draw; i < g_frame.draws.size(); i++) mid_direct(g_frame.draws[i]);
    }
    g_clip_new = true;
}

static void add_direct(u32 data, u32 qwords)
{
    if (!g_target) return;
    const size_t first_draw = g_frame.draws.size();
    // The stones from under the wheels, dark blots on the dust behind the car. The player does not see them on the main view: they fly backwards.
    if (pc_fixes() && LW(g_target) == 7 && g_texture && !strncmp((const char *)host(g_texture + 8), "XETT_GRAVEL", 11)) return;
    if (dumping()) {
        fprintf(g_hle_log, "dump DIRECT target %u mode %u tex %s %dx%d tw %d th %d ai %02x semi %d qw %u:", LW(g_target), g_mode, g_texture ? (const char *)host(g_texture + 8) : "-",
                g_texture ? LH(g_texture + 0x24) : 0, g_texture ? LH(g_texture + 0x26) : 0, g_texture ? LB(g_texture + 0x48) : 0, g_texture ? LB(g_texture + 0x49) : 0,
                g_texture ? LB(g_texture + 118) : 0, g_texture ? (s8)LB(g_texture + 0x4f) : 0, qwords);
        for (u32 i = 0; i < qwords * 4 && i < 60; i++) fprintf(g_hle_log, " %08x", LW(data + i * 4));
        fprintf(g_hle_log, "\n");
    }
    float ox, oy, w = (float)LW(g_target + 0x1c), h = (float)LW(g_target + 0x20);
    target_offset(g_target, g_mode, ox, oy);
    const float clip[16] = {2 / w, 0, 0, 0, 0, 2 / h, 0, 0, 0, 0, depth_scale(g_target), 0, -1 - 2 * ox / w, -1 - 2 * oy / h, 0, 1};
    const u8 *p = host(data), *end = p + (size_t)qwords * 16;
    u32 first_vertex = (u32)g_frame.vertices.size();
    u32 prim = 0, alpha = g_texture ? LB(g_texture + 118) : 0, alpha_fix = g_texture ? LB(g_texture + 119) : 0x80;
    NativeVertex cur = {}, ring[3];
    cur.r = cur.g = cur.b = cur.a = 0x80;
    cur.w = 1;
    if (g_texture) cur.k = lod_k(LH(g_texture + 0x72));
    float q = 1;
    int kept = 0;
    bool state_new = true;
    // a render target's picture here is the target alone; its TextureInfo may be larger (the screen buffers are 512 x 512)
    float scale_s = 1, scale_t = 1;
    u32 of = g_texture == g_rvm_texture ? g_rvm_target : g_texture == g_prev_texture ? g_prev_target : 0;
    if (g_texture && of) {
        scale_s = (float)(1 << LB(g_texture + 0x48)) / (float)LW(of + 0x1c);
        scale_t = (float)(1 << LB(g_texture + 0x49)) / (float)LW(of + 0x20);
    }

    auto emit = [&](NativeVertex a, NativeVertex b, const NativeVertex &c) {
        if (!(prim & 8)) {                  // IIP off: flat, the colour of the vertex that kicked
            a.r = b.r = c.r, a.g = b.g = c.g, a.b = b.b = c.b, a.a = b.a = c.a;
        }
        if (state_new || g_frame.draws.empty()) {
            NativeDraw d;
            memcpy(d.clip, clip, sizeof clip);
            d.first = (u32)g_frame.vertices.size();
            d.count = 0;
            g_strip_flags = 0;
            u32 save_tex = g_texture;
            if (!(prim & 0x10)) g_texture = 0;      // TME off
            set_draw_state(d);
            g_texture = save_tex;
            d.light = -1;
            d.blend = NB_OPAQUE;
            d.blend_fix = -1;
            if (prim & 0x40) set_blend(d, alpha, alpha_fix);
            g_frame.draws.push_back(d);
            g_by_target[g_draw_target & 15].direct++;
            g_by_target[g_draw_target & 15].target = g_target;
            state_new = false;
        }
        g_frame.vertices.push_back(a);
        g_frame.vertices.push_back(b);
        g_frame.vertices.push_back(c);
        g_frame.draws.back().count += 3;
    };
    auto kick = [&](const NativeVertex &v) {
        g_prims_seen[prim & 7]++;
        switch (prim & 7) {
        case 3:                             // triangles
            ring[kept++] = v;
            if (kept == 3) {
                emit(ring[0], ring[1], ring[2]);
                kept = 0;
            }
            break;
        case 4:                             // strip
            if (kept < 2) {
                ring[kept++] = v;
                break;
            }
            emit(ring[0], ring[1], v);
            ring[0] = ring[1];
            ring[1] = v;
            break;
        case 5:                             // fan
            if (kept < 2) {
                ring[kept++] = v;
                break;
            }
            emit(ring[0], ring[1], v);
            ring[1] = v;
            break;
        case 6: {                           // sprite: two corners
            if (kept == 0) {
                ring[kept++] = v;
                break;
            }
            // the old path takes a sprite's pixel at its corner, a triangle's at its middle: half a GS pixel, for any picture size
            NativeVertex a = ring[0], b = v;
            a.x += 0.5f, a.y += 0.5f, b.x += 0.5f, b.y += 0.5f;
            a.z = b.z;
            a.w = b.w = 1;                  // and its ST is straight
            NativeVertex c = a, d = a;
            c.x = b.x;
            c.s = b.s;
            d.y = b.y;
            d.t = b.t;
            c.r = d.r = b.r, c.g = d.g = b.g, c.b = d.b = b.b, c.a = d.a = b.a;
            a.r = b.r, a.g = b.g, a.b = b.b, a.a = b.a;
            emit(a, c, d);
            emit(d, c, b);
            kept = 0;
            break;
        }
        default:
            break;
        }
    };
    auto set_reg = [&](u32 reg, const u8 *q16) {
        u32 lo, hi, w2;
        memcpy(&lo, q16, 4);
        memcpy(&hi, q16 + 4, 4);
        memcpy(&w2, q16 + 8, 4);
        switch (reg) {
        case 0x0:                           // PRIM
            if (lo != prim) state_new = true;
            prim = lo;
            kept = 0;
            break;
        case 0x1:                           // RGBAQ
            cur.r = q16[0];
            cur.g = q16[4];
            cur.b = q16[8];
            cur.a = q16[12];
            break;
        case 0x2: {                         // ST, Q
            float st[3];
            memcpy(st, q16, 12);
            q = st[2] != 0 ? st[2] : 1;
            cur.s = st[0] / q * scale_s;
            cur.t = st[1] / q * scale_t;
            cur.w = 1 / q;
            break;
        }
        case 0x3:                           // UV: texels, 4 fractional bits
            if (g_texture) {
                cur.s = (lo & 0x3fff) / 16.0f / (float)(1 << LB(g_texture + 0x48)) * scale_s;
                cur.t = (hi & 0x3fff) / 16.0f / (float)(1 << LB(g_texture + 0x49)) * scale_t;
            }
            break;
        case 0x4:                           // XYZF2: Z is above four bits of nothing when PACKED
        case 0x5:                           // XYZ2
            cur.x = (lo & 0xffff) / 16.0f;
            cur.y = (hi & 0xffff) / 16.0f;
            cur.z = (float)(reg == 4 ? w2 >> 4 : w2) / 16777216.0f;
            kick(cur);
            break;
        default:
            break;
        }
    };
    while (p + 16 <= end) {
        u64 tag0;
        u64 regs;
        memcpy(&tag0, p, 8);
        memcpy(&regs, p + 8, 8);
        p += 16;
        u32 nloop = (u32)(tag0 & 0x7fff), flg = (u32)(tag0 >> 58 & 3), nreg = (u32)(tag0 >> 60 & 15);
        bool eop = (tag0 >> 15 & 1) != 0, pre = (tag0 >> 46 & 1) != 0;
        if (nreg == 0) nreg = 16;
        if (pre) {
            prim = (u32)(tag0 >> 47 & 0x7ff);
            kept = 0;
            state_new = true;
        }
        if (flg == 0) {                     // PACKED
            for (u32 l = 0; l < nloop; l++)
                for (u32 r = 0; r < nreg && p + 16 <= end; r++, p += 16) {
                    u32 reg = (u32)(regs >> (r * 4) & 15);
                    if (reg == 0xe) {       // A+D
                        u32 ad = p[8];
                        if (ad == 0x42) {
                            alpha = p[0];
                            alpha_fix = p[4];
                            state_new = true;
                        } else if (ad <= 5) {
                            u8 q16[16] = {};
                            if (ad == 1) {
                                q16[0] = p[0], q16[4] = p[1], q16[8] = p[2], q16[12] = p[3];
                            } else {
                                memcpy(q16, p, 8);
                            }
                            set_reg(ad, q16);
                        }
                    } else if (reg == 0xf) {
                        // NOP
                    } else {
                        set_reg(reg, p);
                    }
                }
        } else if (flg == 1) {              // REGLIST: the registers as they are, RenderEffects' sprites
            size_t words = (size_t)nloop * nreg;
            for (size_t i = 0; i < words && p + 8 <= end; i++, p += 8) {
                u32 reg = (u32)(regs >> ((i % nreg) * 4) & 15), lo, hi;
                memcpy(&lo, p, 4);
                memcpy(&hi, p + 4, 4);
                u8 q16[16] = {};
                u32 w2 = 0;
                switch (reg) {
                case 0x1:                   // RGBAQ: this is where Q comes from here
                    q16[0] = p[0], q16[4] = p[1], q16[8] = p[2], q16[12] = p[3];
                    memcpy(&q, p + 4, 4);
                    break;
                case 0x2:                   // ST
                    memcpy(q16, p, 8);
                    memcpy(q16 + 8, &q, 4);
                    break;
                case 0x4:                   // XYZF2: X, Y, Z 24, F 8
                case 0x5:                   // XYZ2: X, Y, Z 32
                    memcpy(q16, &lo, 2);
                    memcpy(q16 + 4, p + 2, 2);
                    w2 = reg == 4 ? (hi & 0xffffff) << 4 : hi;
                    memcpy(q16 + 8, &w2, 4);
                    break;
                default:
                    memcpy(q16, p, 8);
                    break;
                }
                set_reg(reg, q16);
            }
            if (words & 1) p += 8;
        } else {                            // IMAGE and the rest: not geometry
            p += (size_t)nloop * 16;
        }
        if (eop) break;
    }
    direct_rules(data, first_vertex, first_draw, ox, oy, w, h);
}

// The matrix a strip is drawn with, for the target, pack and local-world in force. Each of them comes as a node of its own and most
// objects change the last only, but a list has runs of such nodes with no strip between them (an object culled after its matrix was set,
// the other views), so the matrix is made when a strip is about to use it (clip_now), not at each node. g_clip_new is raised at the
// node as before: it is what starts a new draw.
static void update_clip()
{
    if (!g_target || !g_pack || !g_local) return;
    g_clip_stale = true;
    g_clip_new = true;
}


// ---- 120 pictures a second: a picture between each two of the race's ------------------------------
// Options > Graphics > Frame Rate above 60 (g_cfg.pictures). The game still makes 60 frames a second, its physics and its logic untouched.
// The renderer draws each frame twice: first "between", with every draw of strips halfway from where the frame before had it, then as
// the frame is; 1/120 s apart (native_vk.cpp). So the picture a player sees is half a frame behind what 60 would show.
// Halfway for a draw is the mean of two clip matrices: this frame's (g_clip), and one made of the camera of the frame before and
// the model's place in the frame before.
//  - The camera of the frame before: a target's matrix packs are made anew in the frame's memory, so a pack is known by its target
//    and its turn among that target's packs in the frame (the first, the second ...), and its quads as the last frame's lists found
//    them are kept under that (pack_seen). A pack that changed by a quarter of its size or more is a cut (another camera): no
//    halfway from that.
//  - The model's place in the frame before: a car's by the car (MidOwner), the rest by mid_resolve once the frame's lists are all
//    read: a draw is known by the address of its first strip and its target, and its local-world matrix then is the model's place
//    then. All that has no past found stands where it stands now, as the scenery does.
// The particles are places on the screen with a depth: moved with the world (mid_direct). The 2D is drawn the same both times.
struct PackSeen {
    u32 frame;
    float p[16], q[8], prev_p[16], prev_q[8];
    bool has_prev;
};
static PackSeen g_packs_seen[16][4];        // by the target's number and the pack's turn on it
static struct {
    u32 frame, n;
    u32 addr[4];
} g_target_packs[16];                       // a target's packs this frame, in the order the lists came to them
struct MidKey {
    u32 strip;
    u8 target;
    u8 taken;                               // a draw of the frame after stands at this very place: it is that draw a frame before
    u8 poly;                                // HP2_MIDAUDIT's: a POLY3D node's
    u32 draw;                               // its draw in g_frame.draws
    u32 texture;                            // HP2_MIDAUDIT's
    const PackSeen *pack;                   // its view, with the view of the frame before; null at a cut
    int half_w, half_h;
    float z_scale;
    float local[16];
};
static std::vector<MidKey> g_mid_now, g_mid_prev;
static std::vector<u32> g_mid_order_now, g_mid_order_prev;      // the same in the order of mid_less
static inline u64 mid_key(const MidKey &k) { return (u64)k.strip << 8 | k.target; }
// by the bits of the place, not its numbers: an order is all that is wanted, and one that holds whatever the floats are
static inline int mid_place_cmp(const MidKey &a, const MidKey &b)
{
    u32 x[3], y[3];
    memcpy(x, a.local + 12, 12);
    memcpy(y, b.local + 12, 12);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}
static inline bool mid_less(const MidKey &a, const MidKey &b)
{
    const u64 ka = mid_key(a), kb = mid_key(b);
    return ka != kb ? ka < kb : mid_place_cmp(a, b) < 0;
}
static u64 g_mid_draws, g_mid_made, g_mid_matched, g_mid_still, g_mid_cuts, g_mid_crowds;
static bool g_node_poly;                    // the node being read is a POLY3D (HP2_MIDAUDIT)

// HP2_MIDAUDIT=1: what the picture between two frames does with every draw of a race, by the kind of thing and its texture, summed
// and written every 30 s. One run lists all that is left standing while the rest moves (the user, 2026-11-14: "some objects of
// the track still jerk; analyse all such at once").
enum { MA_CAR, MA_CAR_NEW, MA_STILL, MA_TURNED, MA_MOVED, MA_NEW, MA_CUT, MA_PARTICLES, MA_PARTICLES_LOST, MA_WORLD, MA_SUN, MA_SHEET, MA_FLAT, MA_2D, MA_OTHER_VIEW, MA_NO_VIEW, MA_KINDS };
static const char *const kMidAudit[MA_KINDS] = {"car: moved with the car",
                                                "car: new, as it stands",
                                                "strips: at the very place of the frame before",
                                                "strips: turned where it stands, halfway",
                                                "strips: halfway from where it was",
                                                "strips: no frame before, as it stands",
                                                "strips: a cut, the frame's own picture",
                                                "particles: each sprite by its particle",
                                                "particles: sprites with no particle found, moved with the world",
                                                "packets: moved with the world",
                                                "packets: a sheet at the lens, turned with the camera",
                                                "packets: a sheet at the lens, NOT MOVED",
                                                "packets: no depth test, NOT MOVED",
                                                "packets: the 2D layer, not moved",
                                                "packets: another view (mirror, reflections), once a frame",
                                                "packets: no view known, NOT MOVED"};
struct MidAuditRow {
    char name[25];
    u8 target, kind, poly;
    u64 n;
    float most, most2;
};
static std::unordered_map<u64, MidAuditRow> g_mid_audit;
static const bool g_mid_auditing = getenv("HP2_MIDAUDIT") != nullptr;
static void mid_audit(u32 texture, u32 target, int kind, bool poly, float amount = 0, float amount2 = 0)
{
    const u64 key = (u64)texture << 16 | (u64)(target & 15) << 8 | (u64)kind << 1 | (poly ? 1 : 0);
    auto it = g_mid_audit.find(key);
    if (it == g_mid_audit.end()) {
        MidAuditRow row = {};
        const char *name = texture ? (const char *)host(texture + 8) : "-";
        if (name) strncpy(row.name, name, 24);
        row.target = (u8)target, row.kind = (u8)kind, row.poly = poly;
        it = g_mid_audit.emplace(key, row).first;
    }
    it->second.n++;
    it->second.most = std::max(it->second.most, amount);
    it->second.most2 = std::max(it->second.most2, amount2);
}
static void still60_write()
{
    for (int k = 0; k < S60_KINDS; k++) {
        auto &m = g_still60[k];
        if (m.empty()) continue;
        std::unordered_map<std::string, u64> by_name;
        for (const auto &r : m) by_name[r.second.name] += r.second.n;
        std::vector<std::pair<std::string, u64>> rows(by_name.begin(), by_name.end());
        std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
        fprintf(g_hle_log, "still60: frame %u: %s:", g_frame_no, kStill60[k]);
        for (size_t i = 0; i < rows.size() && i < 8; i++) fprintf(g_hle_log, " %s %llu", rows[i].first.c_str(), (unsigned long long)rows[i].second);
        if (rows.size() > 8) fprintf(g_hle_log, " (and %zu more)", rows.size() - 8);
        fputc(10, g_hle_log);
        m.clear();
    }
}
static void mid_audit_write()
{
    std::vector<const MidAuditRow *> rows;
    for (const auto &r : g_mid_audit) rows.push_back(&r.second);
    std::sort(rows.begin(), rows.end(), [](const MidAuditRow *a, const MidAuditRow *b) {
        if (a->kind != b->kind) return a->kind < b->kind;
        if (a->n != b->n) return a->n > b->n;
        return strcmp(a->name, b->name) < 0;
    });
    fprintf(g_hle_log, "midaudit: table at frame %u, %zu rows\n", g_frame_no, rows.size());
    for (const MidAuditRow *r : rows)
        fprintf(g_hle_log, "midaudit: | %s | target %u | %s%s | %llu draws | %.3f | %.3f\n", kMidAudit[r->kind], r->target, r->name, r->poly ? " (poly)" : "",
                (unsigned long long)r->n, r->most, r->most2);
}

static const PackSeen *pack_seen(u32 pack)
{
    const u32 target = g_draw_target & 15;
    auto &t = g_target_packs[target];
    if (t.frame != g_frame_no) t.frame = g_frame_no, t.n = 0;
    u32 turn = 0;
    while (turn < t.n && t.addr[turn] != pack) turn++;
    if (turn == t.n) {
        if (t.n >= 4) return nullptr;
        t.addr[t.n++] = pack;
    }
    PackSeen *s = &g_packs_seen[target][turn];
    if (s->frame != g_frame_no) {
        const bool follows = s->frame + 1 == g_frame_no;
        if (follows) memcpy(s->prev_p, s->p, sizeof s->p), memcpy(s->prev_q, s->q, sizeof s->q);
        memcpy(s->p, g_now_p, sizeof s->p);
        memcpy(s->q, g_now_q, sizeof s->q);
        s->has_prev = follows;
        if (follows) {
            float differ = 0, size = 0;
            for (int i = 0; i < 16; i++) differ += fabsf(s->p[i] - s->prev_p[i]), size += fabsf(s->p[i]);
            if (differ > size * 0.25f) s->has_prev = false, g_mid_cuts++;
        }
        s->frame = g_frame_no;
    }
    return s;
}

// ---- the scene's catalog: the views' cameras (native_vk.cpp, "the scene's catalog", 2026-12-11) ---------------------------------
// A view's camera as the frame's NativeCam: clip_matrix_host of its pack alone (v), and halfway between the frame before and this one
// (vmid) as mid_matrix makes a draw's: 0.5 (the frame before's + this one's), where the pack has the frame before's. A still draw's clip
// matrix is then v times its local-world matrix, the same sums taken apart. The frame's cameras are few: the last ones are looked at first.
struct CamIn {
    u32 target, pack;
    float p[16], q[8];
    int half_w, half_h;
    float z_scale;
};
static std::vector<CamIn> g_cam_in;         // g_frame.cams' one for one
static uint16_t frame_cam()
{
    const int half_w = (int)(LW(g_target + 0x1c) / 2), half_h = (int)(LW(g_target + 0x20) / 2);
    if (half_w <= 0 || half_h <= 0) return 0;
    const float z_scale = depth_scale(g_target);
    if (g_cam_in.size() != g_frame.cams.size()) return 0;      // (not the frame's own list: none, the draw as before)
    for (size_t i = g_cam_in.size(); i-- > 0;) {
        const CamIn &c = g_cam_in[i];
        if (c.target == g_draw_target && c.pack == g_pack && c.half_w == half_w && c.half_h == half_h && c.z_scale == z_scale &&
            !memcmp(c.p, g_now_p, sizeof c.p) && !memcmp(c.q, g_now_q, sizeof c.q))
            return (uint16_t)(i + 1);
    }
    if (g_frame.cams.size() >= 4096) return 0;
    CamIn in;
    in.target = g_draw_target, in.pack = g_pack;
    memcpy(in.p, g_now_p, sizeof in.p);
    memcpy(in.q, g_now_q, sizeof in.q);
    in.half_w = half_w, in.half_h = half_h, in.z_scale = z_scale;
    NativeCam c;
    c.target = (uint8_t)g_draw_target;
    clip_matrix_host(c.v, g_now_p, g_now_q, nullptr, half_w, half_h, z_scale);
    memcpy(c.vmid, c.v, sizeof c.vmid);
    if (g_double_now) {                     // (mid_matrix's view: the pack had the frame before)
        const PackSeen *ps = pack_seen(g_pack);
        if (ps && ps->has_prev) {
            float prev[16];
            clip_matrix_host(prev, ps->prev_p, ps->prev_q, nullptr, half_w, half_h, z_scale);
            for (int i = 0; i < 16; i++) c.vmid[i] = 0.5f * (prev[i] + c.v[i]);
            c.has_mid = true;
        }
    }
    g_frame.cams.push_back(c);
    g_cam_in.push_back(in);
    return (uint16_t)g_frame.cams.size();
}

// A car's draws (2026-11-14, the user's report of the first version: the body, the shadows and the particles jerk). What
// CarRenderInfo::Render puts into the lists is the car's: its body and wheels, and also its shadow and the flares of its lamps, which
// are polygons made anew every frame with the world's own matrix (POLY3D) and so had no "frame before" to be found by: they stood
// where the frame has them while the car was drawn halfway back, the shadow jumping under the car 60 times a second. And a wheel
// turns half a turn a frame at speed: the mean of its two matrices is a flattened wheel.
// So all a car's render adds moves as one body with the car: the nodes it adds lie in the frame's memory between the allocator's
// place before the call and after it (MidOwner, by the node's address as the lists are read), and the car's place a frame before is
// kept by its CarRenderInfo. No search for a car's draws at all.
struct MidOwner {
    u32 from, to;                           // the frame's memory its nodes are in
    u32 pcar = 0;                           // the Car it is (CarRenderInfo::pCar)
    bool moves;                             // it was drawn the frame before, and not put somewhere else since
    float move[16];                         // where a point of the car's was a frame before: its place then times its place now inverted
    int car = -1;                           // Shadows: High: the car among g_shadow_cars
    float step = 0;                         // with moves: how far the car went in the frame, metres (mid_spin)
};
static std::vector<MidOwner> g_owners;      // this frame's, in the memory's order
struct CarPose {
    u32 info;
    float m[16];
};
static std::vector<CarPose> g_poses_now, g_poses_prev;
struct CarMove {
    u32 car;                                // the Car, as an AcidActiveGroup has it
    float move[16];                         // MidOwner::move
};
static std::vector<CarMove> g_car_moves;    // this frame's cars that were drawn the frame before too
static u64 g_mid_owned, g_mid_direct;
static u32 owner_car(const MidOwner *o) { return o->pcar; }
static const MidOwner *g_owner_last;        // mid_owner_of's last answer: the next node is most often the same car's

// Ambient Occlusion is on in this race (Options > Graphics > Advanced, or HP2_AO)
static bool ao_on()
{
    static const char *env = getenv("HP2_AO");
    return (env ? atoi(env) : g_cfg.ao) && pc_racing();
}

// CarRenderInfo::Render is about to run: where the frame's memory is now, and the car's place (the matrix with the position in it)
static u32 mid_car_begin(Ctx &c, float pose[16])
{
    const u32 pos = c.r[6].w[0], orient = c.r[7].w[0];
    // (the side mirrors' picture needs to know the player's car too: mirror_glass_now; Ambient Occlusion which draws are a car's,
    // NativeDraw::car)
    if ((!g_double_now && !shadows_level() && !(g_cfg.side_mirrors && g_cfg.reflections) && !ao_on()) || !pos || !orient) return 0;
    read_quads(orient, pose, 4);
    memcpy(pose + 12, host(pos), 12);
    pose[3] = pose[7] = pose[11] = 0;
    pose[15] = 1;
    return LW(c.r[28].w[0] - 19388);
}

static void mid_car_end(Ctx &c, u32 info, u32 from, const float pose[16])
{
    if (!from) return;
    const u32 to = LW(c.r[28].w[0] - 19388);
    if (to <= from) return;
    MidOwner o = {};
    o.from = from;
    o.to = to;
    o.pcar = LW(info);
    if (o.pcar && o.pcar == pc_player_car()) g_pcar_now = true;
    for (const CarPose &was : g_poses_prev)
        if (was.info == info) {
            const float dx = was.m[12] - pose[12], dy = was.m[13] - pose[13], dz = was.m[14] - pose[14];
            float back[16];
            if (dx * dx + dy * dy + dz * dz < 64.0f && invert4(pose, back)) mul(o.move, was.m, back), o.moves = true, o.step = sqrtf(dx * dx + dy * dy + dz * dz);
            break;
        }
    // the frame's memory only grows within a frame, but the list is kept in order whatever comes
    if (o.moves) {
        const u32 car = LW(info);           // CarRenderInfo::pCar
        bool known = false;
        for (const CarMove &m : g_car_moves) known |= m.car == car;
        if (!known && car) {
            g_car_moves.emplace_back();
            g_car_moves.back().car = car;
            memcpy(g_car_moves.back().move, o.move, sizeof o.move);
        }
    }
    if (shadows_level()) o.car = shadow_car(c, info, pose, o.moves, o.move);
    auto at = g_owners.end();
    while (at != g_owners.begin() && (at - 1)->from > from) --at;
    g_owners.insert(at, o);
    g_owner_last = nullptr;
    bool known = false;
    for (const CarPose &now : g_poses_now) known |= now.info == info;       // a car is drawn once for each view: one pose
    if (!known) {
        g_poses_now.emplace_back();
        g_poses_now.back().info = info;
        memcpy(g_poses_now.back().m, pose, sizeof g_poses_now.back().m);
    }
}

// whose node this is
static const MidOwner *mid_owner_of(u32 node)
{
    const MidOwner *&last = g_owner_last;
    if (g_owners.empty()) return last = nullptr;
    if (last && node >= last->from && node < last->to) return last;
    size_t lo = 0, hi = g_owners.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (g_owners[mid].to <= node) lo = mid + 1;
        else hi = mid;
    }
    if (lo < g_owners.size() && node >= g_owners[lo].from) return last = &g_owners[lo];
    return nullptr;
}

// ---- stage 8 of the user's plan of 15:33 (2026-12-12, "А можно и эту фичу сразу встроить и сделать этап 8"): the cars as objects --
// CarRenderInfo::Render on the stack (its hook): where the frame's memory was as it began (MidOwner::from: the owner of what it adds,
// mid_owner_of, once the call is over), its Car, and the car's move since the frame before (mid_car_end's, made here before its
// RenderStrips calls: what the card's car objects need as they are handed over, obj_car_emit)
struct CarCall {
    u32 from = 0, pcar = 0;
    bool moves = false;
    float move[16];
    float step = 0;                         // (stage A build 2) with moves: how far the car went in the frame, metres (MidOwner::step's)
};
static CarCall g_car_call;
static CarCall car_call_of(u32 info, u32 from, const float pose[16])
{
    CarCall k;
    k.from = from;
    k.pcar = info ? LW(info) : 0;
    if (!from) return k;
    for (const CarPose &was : g_poses_prev)
        if (was.info == info) {
            const float dx = was.m[12] - pose[12], dy = was.m[13] - pose[13], dz = was.m[14] - pose[14];
            float back[16];
            if (dx * dx + dy * dy + dz * dz < 64.0f && invert4(pose, back)) mul(k.move, was.m, back), k.moves = true, k.step = sqrtf(dx * dx + dy * dy + dz * dz);
            break;
        }
    return k;
}

// A target's view a frame before and now, the world to the screen: for what has no matrix of its own (mid_direct)
static const PackSeen *pack_seen_known(u32 target, u32 pack)
{
    const auto &t = g_target_packs[target & 15];
    if (t.frame != g_frame_no) return nullptr;
    for (u32 turn = 0; turn < t.n; turn++)
        if (t.addr[turn] == pack) {
            const PackSeen *s = &g_packs_seen[target & 15][turn];
            return s->frame == g_frame_no && s->has_prev ? s : nullptr;
        }
    return nullptr;
}

// A draw of GIF packets on a player's view that is tested against the depth: smoke, dust, sparks. Their vertices are places on the
// screen with a depth, so each is a place in the world, and the picture between two frames wants it where the camera halfway back
// sees that place (the particles of the first version stood still on the screen while the world behind them moved). The screen now
// goes to the world by the view's matrix inverted and back to the screen by the mean of the view's two matrices: a matrix laid
// over the draw's own. A car's (g_owner) goes with the car besides.
static void mid_direct(NativeDraw &d)
{
    const u32 id = g_draw_target;
    // the draw's box on the screen and its nearest depth
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f, nearest = 0;
    for (u32 i = 0; i < d.count; i++) {
        const NativeVertex &v = g_frame.vertices[d.first + i];
        x0 = std::min(x0, v.x), x1 = std::max(x1, v.x), y0 = std::min(y0, v.y), y1 = std::max(y1, v.y);
        nearest = std::max(nearest, v.z);
    }
    const float view_w = (float)LW(g_target_ptr + 0x1c), view_h = (float)LW(g_target_ptr + 0x20);
    const float cover = d.count && view_w > 0 && view_h > 0 ? (x1 - x0) * (y1 - y0) / (view_w * view_h) : 0;
    const auto audit = [&](int kind) {
        if (g_mid_auditing) mid_audit(g_texture, id, kind, false, cover, nearest);
        if (kind == MA_SHEET || kind == MA_FLAT || kind == MA_NO_VIEW) still60(kind == MA_SHEET ? S60_SHEET : kind == MA_FLAT ? S60_FLAT : S60_NO_VIEW, g_texture);
    };
    // The mirror and the reflections' views too where they are drawn for each picture (Reflections High, NativeFrame::mid_views;
    // 2026-12-10, the user's 144 Hz screen): their flares and the sun stood at the frame's place while the strips and cars round
    // them moved. Below High those views are the frame's own in every picture (native_vk.cpp, env_own): nothing to move.
    const bool views_each = g_double_now && g_cfg.reflections == 2 && id >= 7 && id <= 13;
    if (id < 1 || (id > 4 && !views_each)) {
        audit(id == 0 ? MA_2D : MA_OTHER_VIEW);
        return;
    }
    if (!d.depth_test) {
        audit(MA_FLAT);
        return;
    }
    u32 pack = 0;
    for (const auto &v : g_view_pack)
        if (v.target == g_target_ptr) pack = v.pack;
    const PackSeen *seen = pack ? pack_seen_known(id, pack) : nullptr;
    if (!seen) {
        audit(MA_NO_VIEW);
        return;
    }
    // The sun's rays and halo are drawn at the nearest depth there is (0.999999): a sheet over the lens, not a place in the world,
    // and taken as one it is the camera's own place, which the view of a frame before throws anywhere. Smoke 30 m off is at 0.0005;
    // 0.25 is a few centimetres from the camera.
    // The sun's own sheets (its rays, its halo) are laid round where the sun is seen, and the sun is a direction: they turn with
    // the camera as a place infinitely far would, and keep their depth. Any other sheet is left as the frame has it.
    // The depth in the view's own scale (d.clip[10], depth_scale): the mirror's and the reflections' buffers are 16 bits, their lens
    // is 65535, 0.004 here. Read unscaled, the mirror's own plates over all of it (OverlayRVMImages: RVM, RVM_MASK, at the target's
    // ZMax) were taken for the world 4 m off and moved in every picture between: the whole mirror flickered, the more the faster
    // (the user, 2026-12-10, 144 Hz, Reflections High).
    const bool sheet = nearest * d.clip[10] > 0.25f;
    const bool sun = sheet && g_texture && !strncmp((const char *)host(g_texture + 8), "SUN", 3);
    if (sheet && !sun) {
        audit(MA_SHEET);
        return;
    }
    audit(sun ? MA_SUN : MA_WORLD);
    const int half_w = LW(g_target_ptr + 0x1c) / 2, half_h = LW(g_target_ptr + 0x20) / 2;
    const float z_scale = depth_scale(g_target_ptr);
    // In doubles from the pack's own floats: the view's matrix has entries from 1e-17 to 2, and what is wanted is the small
    // difference of two of them that are nearly the same. (In floats the sun's sprites, far off, lost their rays in the picture between.)
    double now[16], prev[16], back[16];
    clip_matrix_d(now, seen->p, seen->q, nullptr, half_w, half_h, z_scale);
    clip_matrix_d(prev, seen->prev_p, seen->prev_q, g_owner && g_owner->moves ? g_owner->move : nullptr, half_w, half_h, z_scale);
    if (!invert4d(now, back)) return;
    double over[16];                        // (the view before times the view now inverted, plus one) over two: all but the unit matrix
    for (int col = 0; col < 4; col++)
        for (int r = 0; r < 4; r++) {
            double sum = 0;
            for (int k = 0; k < 4; k++) sum += prev[k * 4 + r] * back[col * 4 + k];
            over[col * 4 + r] = 0.5 * (sum + (col == r ? 1.0 : 0.0));
        }
    double own[16];                         // the draw's own matrix: the screen's pixels to the view's clip space
    for (int i = 0; i < 16; i++) own[i] = d.clip[i];
    if (sun) {
        // every vertex at the depth of what is infinitely far: z = a w + b there, and w has no end, so z over w is a
        int k = 0;
        for (int i = 1; i < 3; i++)
            if (fabs(now[3 + 4 * i]) > fabs(now[3 + 4 * k])) k = i;
        if (now[3 + 4 * k] == 0) return;
        own[8] = own[9] = own[10] = own[11] = 0;
        own[14] = now[2 + 4 * k] / now[3 + 4 * k];
    }
    double out[16];
    for (int col = 0; col < 4; col++)
        for (int r = 0; r < 4; r++) {
            double sum = 0;
            for (int k = 0; k < 4; k++) sum += over[k * 4 + r] * own[col * 4 + k];
            out[col * 4 + r] = sum;
        }
    if (sun)                                // and back at the lens: its depth as it was, whatever w came out
        for (int col = 0; col < 4; col++) out[col * 4 + 2] = (double)nearest * (double)d.clip[10] * out[col * 4 + 3];
    for (int i = 0; i < 16; i++) d.clip_mid[i] = (float)out[i];
    d.has_mid = true;
    // The GS's level of these is log2(1 / Q) + K, and the game's sprites (the sun's sheets among them) have Q 1: the level is K,
    // at or below 0 the mag filter. The matrix above turns the sheet as the camera halfway sees it, and its W comes out a little
    // above or below 1 over the screen: where above, the level was past 0 and the min filter took the nearest texel (the sun's
    // rays in steps on one half of the screen, above 60 pictures a second; a player's complaint, 2026-12-08). The level stays
    // the game's: native.frag leaves log2(1 / Q) out for these (kTexQOne).
    d.q_one = true;
    for (u32 i = 0; i < d.count && d.q_one; i++) d.q_one = g_frame.vertices[d.first + i].w == 1.0f;
    g_mid_direct++;
}

// ---- the particles, each by its own move (2026-11-14, the user: "take the particles and the smoke out of the zone of risk") ----
// A particle is a place in the world that moves: smoke drifts, sparks and gravel fly, and a puff is born at the wheel of a car that
// is itself drawn half a step back in the picture between. Moved "with the world" as one sheet, a spark stood still between two
// frames and a new puff showed half a car's step ahead of its wheel. Now each sprite goes halfway from where its particle was:
//  - AcidEffectSystem::RenderEffects (0x128da0) makes a packet of sprites for each group of particles in the frame's memory and
//    attaches it (eAttachDirectData): what lies in the memory that call took is a packet of particles (mid_particle_data), with
//    no names asked;
//  - the systems' particles are read as RenderEffects begins, once a frame: each one's place (AcidParticle +16), its life (+8) and
//    its group's car (AcidActiveGroup +16), kept by the particle's address till the next frame;
//  - a sprite's middle on the screen with its depth is a place in the world; the nearest particle to it is its particle. If that
//    one was there a frame before (the same slot, its life not gone up), the sprite goes halfway from its place then. Born since,
//    on a car: from where the car had that place a frame before (it moves with the car). Born since, on nothing: where it is;
//  - the sprites' vertices for the picture between are a second copy after the frame's own (NativeDraw::mid_first), shifted on
//    the screen; the draw's matrix stays.
// NativeDraw::flags: native.vert's MID_W. Sprites of particles whose second copy halfway carries, in its w, the distance of each
// sprite's place now over the halfway one: the picture between goes along the clip space's line, as the world's strips do, not along
// the screen's (port_sprites_mid, mid_particles). Its size halfway: by that ratio where the sprite was further off (coming nearer),
// its own where it was nearer (going away: as drawn now, never over the game's cap in pixels). A sprite not moved: 1, as before.
// The copy's colour is the one halfway (the shader mixes it as the place). The 2D layer's moved or recoloured objects too (hud_between,
// their copies' w 1: the screen's straight line, as before; the colour the mean of the two frames').
static const u32 kMidWFlag = 0x8000000;
// NativeDraw::flags: native.vert's SHEET (2026-12-11, the user's "Смешивать соседние"). The port's sprites whose cell of the sheet
// (AcidParticle::Frame: the game's step moves it on as the Life passes a cell's length, 1024 / the emitter's frames a second) is
// another this frame than the frame before: the copy halfway has, in its s and t, the frame before's cell, and the pictures between
// lay it over the frame's by how far back they are (1 - f), as the place and the colour go: the cell changes over the frame's way
// at any rate, not at whichever picture is the frame's (3 or 2 at 144). The frame's own picture is the game's cell, so at 60 nothing.
static const u32 kSheetFlag = 0x10000000;
struct MidParticle {
    u32 at;                                 // the AcidParticle
    float x, y, z;
    s16 life;
    u32 car;
    u8 frame = 0;                           // its cell of the sheet (AcidParticle::Frame, +31)
};
static std::vector<MidParticle> g_parts_now, g_parts_prev;      // the frame before's in the order of their addresses
static u32 g_parts_systems[4], g_parts_systems_n;               // the systems read this frame
struct MidRange {
    u32 from, to;
};
static std::vector<MidRange> g_particle_ranges;                 // the frame's memory RenderEffects took, this frame
static u64 g_mid_sprites, g_mid_sprites_tracked, g_mid_sprites_born, g_mid_sprites_lost;

// RenderEffects is about to run for a view: the system's particles (once a frame), and where the frame's memory is
static u32 g_fx_system, g_fx_view;       // TEMP HP2_FXLOG
static u32 g_fx_from;                    // where the frame's memory stood as RenderEffects began (HP2_PARTCHECK)
u32 native_particles_begin(Ctx &c)
{
    g_fx_system = c.r[4].w[0], g_fx_view = c.r[5].w[0];
    g_fx_from = LW(c.r[28].w[0] - 19388);
    if (!g_double_now) return 0;
    const u32 system = c.r[4].w[0];
    bool known = false;
    for (u32 i = 0; i < g_parts_systems_n; i++) known |= g_parts_systems[i] == system;
    if (!known && g_parts_systems_n < 4 && system) {
        g_parts_systems[g_parts_systems_n++] = system;
        // AcidEffectSystem: ActiveGroupList at +0 (a bTList: the list is its own last node); AcidActiveGroup: pCar +16, ParticleList +20
        u32 groups = 0;
        for (u32 group = LW(system); group && group != system && groups < 1024; group = LW(group), groups++) {
            const u32 car = LW(group + 16), list = group + 20;
            u32 n = 0;
            for (u32 part = LW(list); part && part != list && n < 2048; part = LW(part), n++) {
                MidParticle m;
                m.at = part;
                memcpy(&m.x, host(part + 16), 12);
                m.life = (s16)LH(part + 8);
                m.car = car;
                m.frame = LB(part + 31);
                g_parts_now.push_back(m);
            }
        }
    }
    return LW(c.r[28].w[0] - 19388);
}

void native_particles_end(Ctx &c, u32 from)
{
    {   // TEMP HP2_FXLOG=1: what RenderEffects did for each view
        static const bool on = getenv("HP2_FXLOG") != nullptr;
        if (on && g_frame_no % 120 == 0) {
            const u32 system = g_fx_system, view = g_fx_view;
            u32 groups = 0, with_car = 0, parts = 0, mask = 0xffffffff, first_car = 0;
            for (u32 group = LW(system); group && group != system && groups < 1024; group = LW(group), groups++) {
                const u32 car = LW(group + 16), list = group + 20;
                if (car) with_car++, mask &= LW(car + 1300), first_car = first_car ? first_car : car;
                for (u32 part = LW(list); part && part != list && parts < 4096; part = LW(part)) parts++;
            }
            fprintf(g_hle_log, "fxlog: frame %u system %08x view %u (target %u): %u groups (%u on cars, their view masks and-ed %08x), %u particles; frame memory at %08x, visible particles %d%c",
                    g_frame_no, system, view ? LW(view) : 99, LW(pc_call(0x105838)) ? LW(LW(pc_call(0x105838))) : 99, groups, with_car, mask, parts, LW(c.r[28].w[0] - 19388),
                    (int)LW(system + 88), 10);
        }
    }
    port_sprites_check(from ? from : g_fx_from, LW(c.r[28].w[0] - 19388));
    if (!from) return;
    const u32 to = LW(c.r[28].w[0] - 19388);
    if (to > from) g_particle_ranges.push_back({from, to});
}

static bool mid_particle_data(u32 data)
{
    for (const MidRange &r : g_particle_ranges)
        if (data >= r.from && data < r.to) return true;
    return false;
}

// the draws from first_draw on are one packet of particles' sprites
static void mid_particles(size_t first_draw)
{
    const u32 id = g_draw_target;
    const bool views_each = g_double_now && g_cfg.reflections == 2 && id >= 8 && id <= 13;    // the reflections as the mirror (mid_direct)
    if ((id < 1 || id > 4) && id != 7 && !views_each) {
        if (g_mid_auditing)
            for (size_t i = first_draw; i < g_frame.draws.size(); i++) mid_audit(g_texture, id, MA_OTHER_VIEW, false);
        return;
    }
    u32 pack = 0;
    for (const auto &v : g_view_pack)
        if (v.target == g_target_ptr) pack = v.pack;
    const PackSeen *seen = pack ? pack_seen_known(id, pack) : nullptr;
    if (!seen) {
        if (g_mid_auditing)
            for (size_t i = first_draw; i < g_frame.draws.size(); i++) mid_audit(g_texture, id, MA_NO_VIEW, false);
        if (g_double_now && g_frame.draws.size() > first_draw) still60(S60_NO_VIEW, g_texture, (u32)(g_frame.draws.size() - first_draw));
        return;
    }
    const int half_w = LW(g_target_ptr + 0x1c) / 2, half_h = LW(g_target_ptr + 0x20) / 2;
    const float z_scale = depth_scale(g_target_ptr);
    double now[16], prev[16], back[16];
    clip_matrix_d(now, seen->p, seen->q, nullptr, half_w, half_h, z_scale);
    clip_matrix_d(prev, seen->prev_p, seen->prev_q, nullptr, half_w, half_h, z_scale);
    if (!invert4d(now, back)) return;
    const auto apply = [](const double *m, const double *v, double *out) {
        for (int r = 0; r < 4; r++) out[r] = m[r] * v[0] + m[4 + r] * v[1] + m[8 + r] * v[2] + m[12 + r] * v[3];
    };
    // Where this view has each particle on the screen, made when a sprite first needs it: for a sprite whose depth says nothing
    // (the mirror's dust is all at depth 0, the lightning far off is at the far end), its particle is the one drawn where it is.
    static std::vector<float> on_screen;
    bool screened = false;
    const size_t draws = g_frame.draws.size();
    for (size_t di = first_draw; di < draws; di++) {
        NativeDraw &d = g_frame.draws[di];
        if (!d.count || d.count % 6 || d.clip[0] == 0 || d.clip[5] == 0 || d.clip[10] == 0) {
            mid_direct(d);                  // not sprites as two triangles each: as one sheet, with the world
            continue;
        }
        const u32 m0 = (u32)g_frame.vertices.size();
        g_frame.vertices.resize(m0 + d.count);
        const NativeVertex *in = &g_frame.vertices[d.first];
        NativeVertex *out = &g_frame.vertices[m0];
        memcpy(out, in, d.count * sizeof(NativeVertex));
        for (u32 k = 0; k < d.count; k++) out[k].w = 1.0f;     // (MID_W's ratio: a sprite not moved below stays as the frame has it)
        u32 tracked = 0, born = 0, lost = 0;
        for (u32 at = 0; at + 6 <= d.count; at += 6) {
            // the sprite's middle: of its box on the screen, at the mean of its depths
            float x0 = in[at].x, x1 = x0, y0 = in[at].y, y1 = y0, zsum = 0;
            for (int k = 0; k < 6; k++) {
                x0 = std::min(x0, in[at + k].x), x1 = std::max(x1, in[at + k].x);
                y0 = std::min(y0, in[at + k].y), y1 = std::max(y1, in[at + k].y);
                zsum += in[at + k].z;
            }
            const double mid[4] = {0.5 * (x0 + x1), 0.5 * (y0 + y1), zsum / 6.0, 1.0};
            const double clip[4] = {d.clip[0] * mid[0] + d.clip[12], d.clip[5] * mid[1] + d.clip[13], d.clip[10] * mid[2] + d.clip[14], 1.0};
            double w4[4];
            apply(back, clip, w4);
            if (fabs(w4[3]) < 1e-30) continue;
            double here[3] = {w4[0] / w4[3], w4[1] / w4[3], w4[2] / w4[3]};
            // its particle: the nearest, within 2 m, or 5 % of how far off it is (the depth buffer's steps grow with the distance)
            const MidParticle *mine = nullptr;
            bool by_screen = false;         // found by where it is drawn, not by its depth: the sprite keeps its depth
            const double off = 0.05 / fabs(w4[3]);      // the clip space's w of the place: about its distance
            double least = std::max(4.0, std::min(off * off, 400.0));
            for (const MidParticle &part : g_parts_now) {
                const double dx = part.x - here[0], dy = part.y - here[1], dz = part.z - here[2], far = dx * dx + dy * dy + dz * dz;
                if (far < least) least = far, mine = &part;
            }
            if (!mine) {
                if (!screened) {
                    screened = true;
                    on_screen.resize(g_parts_now.size() * 2);
                    for (size_t i = 0; i < g_parts_now.size(); i++) {
                        const double at4[4] = {g_parts_now[i].x, g_parts_now[i].y, g_parts_now[i].z, 1.0};
                        double c4[4];
                        apply(now, at4, c4);
                        const bool ahead = c4[3] > 1e-6;
                        on_screen[i * 2] = ahead ? (float)((c4[0] / c4[3] - d.clip[12]) / d.clip[0]) : 1e9f;
                        on_screen[i * 2 + 1] = ahead ? (float)((c4[1] / c4[3] - d.clip[13]) / d.clip[5]) : 1e9f;
                    }
                }
                float nearest = 2.25f;      // a pixel and a half of the GS's
                for (size_t i = 0; i < g_parts_now.size(); i++) {
                    const float dx = on_screen[i * 2] - (float)mid[0], dy = on_screen[i * 2 + 1] - (float)mid[1], far = dx * dx + dy * dy;
                    if (far < nearest) nearest = far, mine = &g_parts_now[i];
                }
                if (mine) here[0] = mine->x, here[1] = mine->y, here[2] = mine->z, by_screen = true;
            }
            double was[4] = {here[0], here[1], here[2], 1.0};
            if (!mine) {
                lost++;
                if (g_mid_auditing) mid_audit(g_texture, id, MA_PARTICLES_LOST, false, (float)(x1 - x0), (float)mid[2]);
            } else {
                const MidParticle *before = nullptr;
                size_t lo = 0, hi = g_parts_prev.size();
                while (lo < hi) {
                    const size_t m = (lo + hi) / 2;
                    if (g_parts_prev[m].at < mine->at) lo = m + 1;
                    else hi = m;
                }
                if (lo < g_parts_prev.size() && g_parts_prev[lo].at == mine->at && g_parts_prev[lo].life >= mine->life) before = &g_parts_prev[lo];
                if (before) {
                    const double mx = before->x - mine->x, my = before->y - mine->y, mz = before->z - mine->z;
                    if (mx * mx + my * my + mz * mz < 9.0) was[0] += mx, was[1] += my, was[2] += mz, tracked++;    // 3 m a frame and more: another one in its slot
                    else before = nullptr;
                }
                if (!before) {
                    born++;
                    if (mine->car)
                        for (const CarMove &cm : g_car_moves)
                            if (cm.car == mine->car) {
                                const double p3[3] = {here[0], here[1], here[2]};
                                for (int r = 0; r < 3; r++) was[r] = cm.move[r] * p3[0] + cm.move[4 + r] * p3[1] + cm.move[8 + r] * p3[2] + cm.move[12 + r];
                                break;
                            }
                }
            }
            // halfway: the mean of where the view before had its place then and where this view has it now
            // (both in the views' own clip space, w and all: the mean of the two is what a draw of strips gets from its two matrices.
            // The first try took this view's side from the sprite's corner, where w is 1, and the mean was all the frame before's.)
            double then[4], here_now[4];
            const double here4[4] = {here[0], here[1], here[2], 1.0};
            apply(prev, was, then);
            apply(now, here4, here_now);
            const double half[4] = {0.5 * (then[0] + here_now[0]), 0.5 * (then[1] + here_now[1]), 0.5 * (then[2] + here_now[2]), 0.5 * (then[3] + here_now[3])};
            if (half[3] < 1e-6 || here_now[3] < 1e-6) continue;     // behind the camera: as the frame has it
            // the sprite moves on the screen by as much as its place does
            const float sx = (float)((half[0] / half[3] - here_now[0] / here_now[3]) / d.clip[0]), sy = (float)((half[1] / half[3] - here_now[1] / here_now[3]) / d.clip[5]);
            const float sz = by_screen ? 0.0f : (float)((half[2] / half[3] - here_now[2] / here_now[3]) / d.clip[10]);
            if (!(fabsf(sx) < 4096.0f && fabsf(sy) < 4096.0f)) continue;
            // the distance now over the halfway one (kMidWFlag), and the size halfway, about the sprite's middle
            const float r = (float)(here_now[3] / half[3]), size = std::min(r, 1.0f);
            const float cx = (float)mid[0], cy = (float)mid[1];
            for (int k = 0; k < 6; k++) {
                NativeVertex &v = out[at + k];
                v.x = cx + sx + (in[at + k].x - cx) * size;
                v.y = cy + sy + (in[at + k].y - cy) * size;
                v.z = std::max(0.0f, std::min(1.0f, in[at + k].z + sz));
                v.w = r;
            }
        }
        d.mid_first = m0;
        d.mid_verts = true;
        d.flags |= kMidWFlag;
        g_mid_direct++;
        g_mid_sprites += d.count / 6, g_mid_sprites_tracked += tracked, g_mid_sprites_born += born, g_mid_sprites_lost += lost;
        if (g_mid_auditing) mid_audit(g_texture, id, MA_PARTICLES, false, (float)tracked, (float)born);
    }
}

// ---- Particles: Advanced and High (Options > Graphics > Advanced; the user, 2026-11-14) ---------------------------------
// The PS2's: AcidEffectSystem::RenderEffects (0x128da0) makes a sprite of every particle a view shows and hands the view a packet of
// them for each group (eAttachDirectData, 0x110378). A sprite's middle is cut to a whole pixel of the 512 across and its corners to
// sixteenths: at ten times the PS2's lines smoke comes on in steps, and the picture between two frames has to find each sprite's
// particle again by where it was drawn (mid_particles).
// Advanced: the port makes the sprites instead, by the same rules read from that function (which groups a view shows, the place on the
// screen by the view's own matrices, the size and the spin and the colour by the emitter's curves over the particle's life, the cap
// in pixels, the far limit) with nothing cut to a grid, and knows each sprite's particle. It still asks the game to attach a packet for
// each group, an empty one: the game sorts it among the rest that is transparent and sets its texture as it would its own, and
// the list's node, known by the packet's address, is where the sprites go in (port_sprites_emit).
// High (the menu's Advanced since 2026-11-17): particles of the port's own, as many and from as far as the game's, made into sprites
// by the GPU ("Particles: High" further down).
// The game's code for the particles runs at every level, untouched; they touch nothing else in the game.
// The setting has two (the user, 2026-11-17): Original, the game's own sprites as its own code makes them, and Advanced: the game's
// own particles, every one of them and nothing else, made into sprites by the port (level 1, port_sprites_build) and drawn with
// soft edges (the ball of smoke: native.frag's SOFT). For half a day Advanced was level 2, particles of the port's own that the
// GPU moves ("High" below): as many and from as far as the game's, and still not the game's - its dust and its tyres' smoke raced
// each other where the game's do not (the user: "the shader cannot do the original's logic one to one; the soft edges are the
// one change I want"). Level 2 is left for HP2_PARTICLES=2.
static int particles_level()
{
    static const char *env = getenv("HP2_PARTICLES");
    return env ? atoi(env) : g_cfg.particles ? 1 : 0;      // (the working build's Advanced 3, level 2, dropped on the user's word 2026-12-02)
}
// the working build's Optimized (work/smoke, 2026-12-02): the soft sprites drawn at 1 / 2 or 1 / 4 of the picture's size (native_vk.cpp)
int native_smoke_scale()
{
    return g_cfg.particles == 2 ? 4 : 1;      // Optimized (the half, Advanced 1, dropped on the user's word 2026-12-02)
}
// How many of the port's own particles are born and from how far, by the game's own: as many and from as far. They were twice
// both (till 2026-11-17), and far off, where the game never showed a particle, the dust and the smoke of a car were a few pixels
// each of two colours over one another and never still (the user: "the particles race"; at the game's own numbers they do not).
static const float kPartDensity = 1.0f, kPartFar = 1.0f;
// NativeDraw::flags of a draw of the port's sprites of the game's particles: its vertices have the soft sprite's own (native.vert,
// SOFT_2D: the corner in the normal's place, the radius in metres in 1 / w's) and its light the view's (port_sprites_build)
static const u32 kSoft2dFlag = 0x40000;
// A ball of smoke's distance (2026-12-11, the user's "так делай"): the sprite's depth as the game cuts it for the GS (the float z's
// bits, shifted by acidzshift, 4: 19 bits of Z / W's fraction) goes in steps of about d^2 x 3.8e-6 m with the camera's NearZ of
// 0.5 m: 4 cm at 100 m, 3.8 m at 1 km, 8.6 m at 1.5 km, 15 m at 2 km. The PS2 cut the world's depth the same way; the port's
// world is a 32-bit float (some 0.4 m off at 1.5 km). So a far puff's share in front of what lies behind it (native.frag,
// soft_share) and its front's depth test (native.vert, soft_front) jumped a step at a time as it drifted: the Island's volcano
// smoke behind the mountain flickered and its light grey haze came and went (the user, 2026-12-11). The sprites of a view whose
// soft numbers are made carry the depth uncut (the same bits, the fraction kept); native.vert cuts it back to the bit for a sprite
// drawn flat, and takes the ball's middle and front from it uncut (the view's numbers, q[7] = 1). HP2_SOFTFINE=0: cut, as before.
static const bool g_soft_fine = !(getenv("HP2_SOFTFINE") && atoi(getenv("HP2_SOFTFINE")) == 0);
// Puffs drawn in their own order (2026-12-11, the user's "давай так сделаем"). The game draws each emitter's group of particles
// whole, as one key of its alpha list: the mean of its particles' depths (RenderEffects, 0x128da0: the sum of their integer depths
// over their count, eAttachDirectData), sorted back to front (SortAlphaKeys). The Island's volcano is four groups out of one place
// (XE_Volc_White_1 light grey, XE_Volc_Black and XE_Volc_Cloud_01 dark, all SMOKE_CS; the fire): each birth and death moves a
// group's mean, and when the dark cloud's came nearer than the light one's the cloud was drawn over the light smoke whole - the
// light grey went out and came back (the user: "sometimes the light grey goes and only the dark grey stays"). Now the groups of one
// texture whose depths (each sprite's middle, give or take its radius) overlap are one batch, its sprites sorted far to near one by
// one, its key the mean of all its sprites' depths (one group alone: the game's own key). Groups apart keep their place among the
// rest of the alpha list. HP2_PARTCHECK keeps the game's. HP2_PARTSORT=0: the game's order.
static const bool g_part_sort = !(getenv("HP2_PARTSORT") && atoi(getenv("HP2_PARTSORT")) == 0);

struct PortBatch {
    u32 marker;                             // the empty packet in the frame's memory; 0: not attached (HP2_PARTCHECK)
    u32 first, count;                       // sprites: six of g_port_verts and one of g_port_parts each
    u32 view, group;
    int gpu = -1, light = -1;               // High: the port's own group (g_gpu_groups) and its block among the frame's lights
    bool sheet = false;                     // a sprite of it has another cell of the sheet than the frame before (kSheetFlag)
};
static std::vector<PortBatch> g_port_batches;
static bool gpu_sprites_emit(const PortBatch &b);
static void gpu_build(Ctx &c, u32 system, u32 view);
static void gpu_frame();
static std::vector<NativeVertex> g_port_verts;
// Each sprite as it was halfway between the frame before and this one (2026-12-10, the user's "Частицы и блюр"): six of them as
// g_port_verts has, at the same middle on the screen, the size, the turn and the colour by the emitter's curves at the particle's
// age then (its life the mean of the frame before's and this one's). Born since: this frame's. port_sprites_mid makes the picture
// between's copy from these, so at any rate above 60 a puff grows, turns and fades between the game's frames as well as it moves.
static std::vector<NativeVertex> g_port_half;
static std::vector<MidParticle> g_port_parts;
static u64 g_port_sprites_n, g_port_groups_n;
static bool g_port_checking;
static u32 g_check_batches, g_check_verts, g_check_parts;

static void port_sprites_frame()
{
    gpu_frame();
    if (g_port_groups_n && g_frame_no % 600 == 0 && getenv("HP2_NATIVELOG"))
        fprintf(g_hle_log, "native: particles, level %d: %llu sprites in %llu packets of the port's so far%c", particles_level(), (unsigned long long)g_port_sprites_n,
                (unsigned long long)g_port_groups_n, 10);
    g_port_batches.clear();
    g_port_verts.clear();
    g_port_half.clear();
    g_port_parts.clear();
}

// a matrix of the game's by a place, w 1 (eMulVector, eRotTransPers, eGetClipFlags)
static inline void part_mul(const float *m, const float *p, float *out)
{
    for (int i = 0; i < 4; i++) out[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
}

static inline s32 part_int(float v)         // cvt.w.s, with what cannot be an integer left at 0
{
    return v > -2.0e9f && v < 2.0e9f ? (s32)v : 0;
}

static void attach_direct(u32 tex, float key, u32 data, u32 qwords)     // eAttachDirectData(TextureInfo *, float, void *, ushort)
{
    Ctx &c = *g_pc_ctx;
    Ctx saved = c;
    c.r[4].d[0] = (u64)(s64)(s32)tex;
    c.r[5].d[0] = (u64)(s64)(s32)data;
    c.r[6].d[0] = qwords;
    c.f[12].f = key;
    c.r[29].d[0] -= 0x200;
    ps2_call(c, 0x110378);
    c = saved;
}

// whether a view shows a group that is on a car (RenderEffects, 0x128f20 on; the rules are spelled out below)
static bool part_group_shown(u32 car, u32 ed, u32 view_id, u32 camera, u32 hidden)
{
    if (!car) return true;
    if (!((LW(car + 1300) >> (view_id & 31)) & 1)) return false;
    const u32 place = LW(ed + 88) - 1;
    const u32 rule = place < 26 ? LW(0x2ad3b0 + place * 4) : 0;
    if (rule == 0x128f78) return !(view_id == 3 || hidden == car);
    if (rule == 0x128f94) return !(view_id != 3 && hidden == car);
    if (rule == 0x128fb0) return !(hidden == car && LW(camera + 448));
    return true;
}

// the empty packet in the frame's memory that stands for a group of the port's in the game's lists: one tag, no loops, the end of
// the packet. 0: no room.
static u32 part_marker(u32 gp)
{
    const u32 cur = (LW(gp - 19388) + 15) & ~15u, end = LW(gp - 19384);
    if (cur < 16 || end < cur + 256) return 0;
    SW(cur, 0x8000), SW(cur + 4, 0), SW(cur + 8, 0), SW(cur + 12, 0);
    SW(gp - 19388, cur + 16);
    return cur;
}

// One view's sprites, a batch for each group of particles it shows. RenderEffects' rules:
//  - a group on a car is shown where the car's word +1300 has the view's bit, and by where on the car it is (EmitterData +88, a
//    table of 26 at 0x2ad3b0): not in the mirror nor on the car the camera sits in (0x128f78); in the mirror, elsewhere not on
//    that car (0x128f94); on that car only while the camera's word +448 is clear (0x128fb0); the rest always;
//  - a particle: its place by the view's matrix +72 inside the view (eGetClipFlags), its depth z by the matrix +68, its place on
//    the screen by the matrix +76 (eRotTransPers); its age 1 - life / the emitter's Life; size and spin by the curve at +320,
//    colour by the one at +256 (hermite_parameter: the matrix by t^3, t^2, t, 1); size in pixels = size * H / depth, H from the
//    camera's angle (CalculateH, 0x104448), no more than MaxPixelSize (+140, 0 is 512), shown above one pixel and nearer than
//    FarClip (+128); a sprite is its pixels wide and 7/8 of them high, turned by the particle's angle plus or minus the spin
//    (the angle's low bit says which); its picture is one cell of the texture's sheet (+25, +26: powers of two) by the frame +31;
//  - the depth is the bits of the float z the matrix +76 gives, cut as the game cuts them (28 bits, shifted by gp -23440).
static void port_sprites_build(Ctx &c, u32 system, u32 view, bool attach)
{
    const u32 gp = c.r[28].w[0];
    const u32 view_id = LW(view), camera = LW(view + 56);
    const u32 a_view = LW(view + 68), a_clip = LW(view + 72), a_screen = LW(view + 76);
    if (!camera || !a_view || !a_clip || !a_screen) return;
    float m_view[16], m_clip[16], m_screen[16], turn, quarter;
    memcpy(m_view, host(a_view), 64);
    memcpy(m_clip, host(a_clip), 64);
    memcpy(m_screen, host(a_screen), 64);
    memcpy(&turn, host(gp - 32080), 4);
    memcpy(&quarter, host(gp - 32076), 4);
    const float tangent = tanf((float)(LH(camera + 132) >> 1) * (6.28318530718f / 65536.0f));
    const float focal = tangent == 0 ? 10.0f : (float)((s32)LW(gp - 25108) >> 1) / tangent;
    const u32 hidden = LW(camera + 444);
    const u32 only = (s8)LB(system + 77) ? LW(system + 64) : 0;
    const u32 shift = LW(gp - 23440) & 31;
    const float far_k = particles_level() >= 2 ? kPartFar : 1.0f;
    // The soft sprite (native.frag, SOFT): what the shaders need of this view, as one of the frame's lights, and of each sprite in
    // its vertices (which corner, and its radius in metres where the strips have their 1 / w: kSoft2dFlag says so). The screen's
    // rows for Z and W go by the distance ahead alone: each is the view's row for that distance times a number, plus a number.
    int soft_light = -1;
    if (!g_port_checking && g_frame.lights.size() < kNativeLightsMost) {
        int axis = 0;
        for (int i = 1; i < 3; i++)
            if (fabsf(m_view[i * 4 + 2]) > fabsf(m_view[axis * 4 + 2])) axis = i;
        const float ahead = m_view[axis * 4 + 2];
        if (fabsf(ahead) > 1e-12f) {
            const float kz = m_screen[axis * 4 + 2] / ahead, kw = m_screen[axis * 4 + 3] / ahead;
            const float cz = m_screen[14] - kz * m_view[14], cw = m_screen[15] - kw * m_view[14];
            const float nearest = 4.0f * kw - kz;       // Z / W is 4 at the nearest the GS's depth holds
            soft_light = (int)g_frame.lights.size();
            g_frame.lights.emplace_back();
            float *q = &g_frame.lights[soft_light].q[0][0];
            memset(q, 0, sizeof(NativeLight));
            q[0] = kz, q[1] = cz, q[2] = kw, q[3] = cw;
            q[4] = fabsf(nearest) > 1e-20f ? std::max((cz - 4.0f * cw) / nearest, 0.0f) : 0.0f;
            q[5] = (float)(1u << (shift + 2)), q[6] = (float)shift;
            q[7] = g_soft_fine && shift >= 4 ? 1.0f : 0.0f;     // the sprites' depth uncut (g_soft_fine)
            static bool told;
            if (!told) {
                told = true;
                fprintf(g_hle_log, "native: soft smoke's distance (2026-12-11): %s\n", q[7] != 0 ? "the particle's own, not cut to the GS's bits (HP2_SOFTFINE=0 off)"
                                                                                                    : "cut to the GS's bits, as before (HP2_SOFTFINE=0)");
            }
        }
    }
    // g_part_sort: the groups wait (pend) with their sprites' depths (dep, from base on), then go out by overlapping clusters
    const bool sorting = attach && !g_port_checking && g_part_sort && g_port_verts.size() == (size_t)g_port_parts.size() * 6 &&
                         g_port_half.size() == g_port_verts.size();
    struct Pending {
        PortBatch b;
        u32 tex;
        double sum;
        float lo, hi;                       // the nearest and the farthest any sprite of it reaches (its middle and its radius)
    };
    static std::vector<Pending> pend;
    static std::vector<float> dep;
    pend.clear(), dep.clear();
    const u32 base = (u32)g_port_parts.size();
    u32 groups = 0;
    for (u32 group = LW(system); group && group != system && groups < 8192; group = LW(group), groups++) {
        const u32 car = LW(group + 16), ed = LW(group + 8);
        if (!ed) continue;
        if (!part_group_shown(car, ed, view_id, camera, hidden)) continue;
        const u32 tex = LW(ed + 20);
        if (!tex) continue;
        if (only && LW(group + 12) != only) continue;
        float life_all, max_px, far;
        memcpy(&life_all, host(ed + 56), 4);
        memcpy(&max_px, host(ed + 140), 4);
        memcpy(&far, host(ed + 128), 4);
        if (max_px == 0) max_px = 512.0f;
        far *= far_k;
        float colour[16], extra[16];
        memcpy(colour, host(ed + 256), 64);
        memcpy(extra, host(ed + 320), 64);
        const u32 pow_w = LB(ed + 25) & 31, pow_h = LB(ed + 26) & 31;
        const float du = 1.0f / (float)(1u << pow_w), dv = 1.0f / (float)(1u << pow_h);
        const u32 list = group + 20, first = (u32)g_port_parts.size();
        bool sheet_any = false;
        double depth_sum = 0;
        float span_lo = 1e30f, span_hi = -1e30f;
        u32 n = 0;
        for (u32 part = LW(list); part && part != list && n < 16384; part = LW(part), n++) {
            const float age = 1.0f - (float)(s16)LH(part + 8) * (1.0f / 1024.0f) * (1.0f / life_all);
            float pos[3], v4[4], cam[4], scr[4];
            memcpy(pos, host(part + 16), 12);
            part_mul(m_clip, pos, v4);
            // The game drops a particle whose middle is outside the view. A sprite of smoke near the camera is hundreds of pixels
            // across and went out all at once as its middle crossed the picture's edge. The port's sprites are dropped by their
            // depth alone and the picture's edge cuts them (the check against the game's packets keeps the game's rule)
            const float lim = fabsf(v4[3]);
            if (!(fabsf(v4[2]) <= lim)) continue;
            if (g_port_checking && !(fabsf(v4[0]) <= lim && fabsf(v4[1]) <= lim)) continue;
            part_mul(m_view, pos, cam);
            part_mul(m_screen, pos, scr);
            if (scr[3] == 0) continue;
            const float q = 1.0f / scr[3], sx = scr[0] * q, sy = scr[1] * q, sz = scr[2] * q;
            if (!(fabsf(sx) < 16384.0f && fabsf(sy) < 16384.0f)) continue;
            const float t2 = age * age, t3 = t2 * age;
            const float size = extra[0] * t3 + extra[4] * t2 + extra[8] * age + extra[12];
            const float spin = extra[1] * t3 + extra[5] * t2 + extra[9] * age + extra[13];
            float pixels = size > 0 ? size * focal / cam[2] : 0;
            if (max_px < pixels) pixels = max_px;
            // halfway (g_port_half): the same particle a frame before, as port_sprites_mid finds it (its slot, its life not gone up,
            // under 3 m off); its age then the mean of the two. Its size at this frame's distance: port_sprites_mid scales it by the
            // distances. None (born since, or the game's check): this frame's.
            float age_h = age;
            bool halfway = false;
            int cell_before = -1;                   // its cell of the sheet a frame before (kSheetFlag)
            if (!g_port_checking && g_double_now) {
                const s16 life_now = (s16)LH(part + 8);
                size_t lo = 0, hi = g_parts_prev.size();
                while (lo < hi) {
                    const size_t m = (lo + hi) / 2;
                    if (g_parts_prev[m].at < part) lo = m + 1;
                    else hi = m;
                }
                if (lo < g_parts_prev.size() && g_parts_prev[lo].at == part && g_parts_prev[lo].life >= life_now) {
                    const MidParticle &was = g_parts_prev[lo];
                    const float mx = was.x - pos[0], my = was.y - pos[1], mz = was.z - pos[2];
                    if (mx * mx + my * my + mz * mz < 9.0f) {
                        age_h = 1.0f - 0.5f * ((float)was.life + (float)life_now) * (1.0f / 1024.0f) * (1.0f / life_all);
                        halfway = true;
                        cell_before = was.frame;
                    }
                }
            }
            const float h2 = age_h * age_h, h3 = h2 * age_h;
            const float size_h = extra[0] * h3 + extra[4] * h2 + extra[8] * age_h + extra[12];
            const float spin_h = extra[1] * h3 + extra[5] * h2 + extra[9] * age_h + extra[13];
            float pixels_h = size_h > 0 ? size_h * focal / cam[2] : 0;
            if (max_px < pixels_h) pixels_h = max_px;
            // The game drops a particle past its emitter's far distance and under one pixel of the GS's, at once: far off a cloud of
            // grey smoke went out whole in one frame (the user, 2026-12-02: "far off the grey smoke sometimes goes out sharply"). The
            // working build: as the game up to both, then faded out past them - to a quarter more of the distance, to half a pixel -
            // by the sprite's alpha. (The check against the game's packets keeps the game's rule.)
            float fade = 1.0f;
            if (g_port_checking) {
                if (!(pixels > 1.0f) || !(cam[2] < far)) continue;
            } else {
                const float far_out = far * 1.25f;
                if (!(pixels > 0.5f) || !(cam[2] < far_out)) continue;
                if (cam[2] > far) fade *= (far_out - cam[2]) / (far_out - far);
                if (pixels < 1.0f) fade *= (pixels - 0.5f) * 2.0f;
            }
            // the sprite's corners about its middle, by its size in pixels and its turn (the game's own, the angle the particle keeps:
            // the step never writes it)
            const u32 angle = LH(part + 10);
            const auto corners_of = [&](float px_size, float spin_of, float (*c)[2]) {
                const u32 delta = (u32)part_int(spin_of) & 0xffff;
                const u32 rot = ((angle & 1) ? angle - delta : angle + delta) & 0xffff;
                if (!rot) {
                    const float hx = px_size * 0.5f, hy = px_size * 0.4375f;
                    for (int i = 0; i < 4; i++) c[i][0] = (i & 1) ? hx : -hx, c[i][1] = (i & 2) ? hy : -hy;
                } else {
                    const float th = (float)rot * turn, sn = sinf(th), cs = sinf(th + quarter);
                    for (int i = 0; i < 4; i++) {
                        const float px = (i & 1) ? px_size : -px_size, py = (i & 2) ? px_size : -px_size;
                        c[i][0] = (cs * px - sn * py) * 0.5f;
                        c[i][1] = (sn * px + cs * py) * 0.4375f;
                    }
                }
            };
            float corner[4][2], corner_h[4][2];
            corners_of(pixels, spin, corner);
            if (halfway) corners_of(pixels_h, spin_h, corner_h);
            const auto colour_of = [&](float a, u8 *out) {
                const float a2 = a * a, a3 = a2 * a;
                for (int k = 0; k < 4; k++) {
                    const float v = colour[k] * a3 + colour[4 + k] * a2 + colour[8 + k] * a + colour[12 + k];
                    out[k] = v > 0 ? (v < 255.0f ? (u8)(int)v : 255) : 0;
                }
                if (fade < 1.0f) {
                    // by its alpha; an added sprite with the GS's FIX for C (its alpha not read: set_blend) by its colour instead
                    const u32 bits = LB(tex + 118);
                    const bool by_fix = (bits >> 4 & 3) == 2, added = (bits & 3) == 0 && (bits >> 2 & 3) == 2;
                    for (int k = by_fix && added ? 0 : 3; k < (by_fix && added ? 3 : 4); k++) out[k] = (u8)(int)((float)out[k] * fade + 0.5f);
                }
            };
            u8 rgba[4], rgba_h[4];
            colour_of(age, rgba);
            if (halfway) colour_of(age_h, rgba_h);
            const u32 frame = LB(part + 31);
            const float u0 = (float)(frame & ((1u << pow_w) - 1)) * du, v0 = (float)((frame >> pow_w) & ((1u << pow_h) - 1)) * dv;
            u32 zbits;
            memcpy(&zbits, &sz, 4);
            // the GS's cut; for a view with the soft numbers and g_soft_fine the same bits with the fraction kept (exact: under 2^24)
            const bool fine = soft_light >= 0 && g_frame.lights[soft_light].q[1][3] != 0;
            const float z = fine ? std::ldexp((float)(zbits & 0x0fffffff), -(int)(shift + 24))
                                 : (float)(((zbits & 0x0fffffff) >> shift) & 0xffffff) / 16777216.0f;
            NativeVertex quad[4];
            for (int i = 0; i < 4; i++) {
                NativeVertex &v = quad[i];
                v = NativeVertex{};
                v.x = sx + corner[i][0], v.y = sy + corner[i][1], v.z = z;
                v.r = rgba[0], v.g = rgba[1], v.b = rgba[2], v.a = rgba[3];
                v.s = u0 + ((i & 1) ? du : 0), v.t = v0 + ((i & 2) ? dv : 0);
                v.w = 1;
                if (soft_light >= 0) {
                    v.nx = (i & 1) ? 127 : -127, v.ny = (i & 2) ? 127 : -127;
                    v.w = 0.5f * pixels * cam[2] / focal;
                }
            }
            static const int kOrder[6] = {0, 1, 2, 1, 2, 3};
            for (int i : kOrder) g_port_verts.push_back(quad[i]);
            // the frame before's cell, where it was another (kSheetFlag)
            const bool new_cell = cell_before >= 0 && (u32)cell_before != frame;
            const float u0b = new_cell ? (float)((u32)cell_before & ((1u << pow_w) - 1)) * du : u0;
            const float v0b = new_cell ? (float)(((u32)cell_before >> pow_w) & ((1u << pow_h) - 1)) * dv : v0;
            sheet_any |= new_cell;
            for (int i : kOrder) {                  // halfway: the same but for the corners, the colour and the cell before
                NativeVertex v = quad[i];
                if (halfway) {
                    v.x = sx + corner_h[i][0], v.y = sy + corner_h[i][1];
                    v.r = rgba_h[0], v.g = rgba_h[1], v.b = rgba_h[2], v.a = rgba_h[3];
                }
                if (new_cell) v.s = u0b + ((i & 1) ? du : 0), v.t = v0b + ((i & 2) ? dv : 0);
                g_port_half.push_back(v);
            }
            MidParticle m;
            m.at = part;
            m.x = pos[0], m.y = pos[1], m.z = pos[2];
            m.life = (s16)LH(part + 8);
            m.car = car;
            m.frame = (u8)frame;
            g_port_parts.push_back(m);
            depth_sum += (double)part_int(cam[2]);
            if (sorting) {
                const float radius = 0.5f * pixels * cam[2] / focal;
                dep.push_back(cam[2]);
                span_lo = std::min(span_lo, cam[2] - radius), span_hi = std::max(span_hi, cam[2] + radius);
            }
        }
        const u32 count = (u32)g_port_parts.size() - first;
        if (!count) continue;
        PortBatch b = {0, first, count, view, group};
        b.light = soft_light;
        b.sheet = sheet_any;
        if (sorting) {
            pend.push_back({b, tex, depth_sum, span_lo, span_hi});
            continue;
        }
        if (attach) {
            const u32 cur = part_marker(gp);
            if (!cur) {
                g_port_parts.resize(first);
                g_port_verts.resize((size_t)first * 6);
                g_port_half.resize((size_t)first * 6);
                break;
            }
            b.marker = cur;
            g_port_batches.push_back(b);
            attach_direct(tex, (float)(depth_sum / (double)count), cur, 1);
        } else {
            g_port_batches.push_back(b);
        }
    }
    if (!sorting || pend.empty()) return;
    if (dep.size() != g_port_parts.size() - base) {     // (never: each sprite has its depth) the game's way, group by group
        for (Pending &q : pend) {
            const u32 cur = part_marker(gp);
            if (!cur) {
                g_port_parts.resize(q.b.first), g_port_verts.resize((size_t)q.b.first * 6), g_port_half.resize((size_t)q.b.first * 6);
                break;
            }
            q.b.marker = cur;
            g_port_batches.push_back(q.b);
            attach_direct(q.tex, (float)(q.sum / (double)q.b.count), cur, 1);
        }
        return;
    }
    // the clusters: by texture, then by the near edge; a group joins the one before while it starts before that one's far edge
    const u32 np = (u32)pend.size();
    static std::vector<u32> by, cl, lead;
    by.resize(np), cl.resize(np);
    for (u32 i = 0; i < np; i++) by[i] = i;
    std::sort(by.begin(), by.end(), [](u32 x, u32 y) { return pend[x].tex != pend[y].tex ? pend[x].tex < pend[y].tex : pend[x].lo < pend[y].lo; });
    u32 nc = 0;
    float reach = 0;
    for (u32 k = 0; k < np; k++) {
        const Pending &q = pend[by[k]];
        if (!k || q.tex != pend[by[k - 1]].tex || q.lo > reach) nc++, reach = q.hi;
        else reach = std::max(reach, q.hi);
        cl[by[k]] = nc - 1;
    }
    lead.assign(nc, np);                    // a cluster's first group in the list's order: the clusters go out in that order
    for (u32 i = 0; i < np; i++) lead[cl[i]] = std::min(lead[cl[i]], i);
    std::stable_sort(by.begin(), by.end(), [](u32 x, u32 y) { return lead[cl[x]] < lead[cl[y]]; });
    // the sprites as built, then back in clusters, each cluster far to near
    static std::vector<MidParticle> parts;
    static std::vector<NativeVertex> verts, half;
    static std::vector<u32> idx;
    parts.assign(g_port_parts.begin() + base, g_port_parts.end());
    verts.assign(g_port_verts.begin() + (size_t)base * 6, g_port_verts.end());
    half.assign(g_port_half.begin() + (size_t)base * 6, g_port_half.end());
    g_port_parts.resize(base), g_port_verts.resize((size_t)base * 6), g_port_half.resize((size_t)base * 6);
    u32 merged = 0;
    for (u32 k = 0; k < np;) {
        const u32 c0 = cl[by[k]];
        idx.clear();
        double sum = 0;
        bool sheet = false;
        const u32 k0 = k;
        for (; k < np && cl[by[k]] == c0; k++) {
            const Pending &q = pend[by[k]];
            for (u32 j = q.b.first - base; j < q.b.first - base + q.b.count; j++) idx.push_back(j);
            sum += q.sum;
            sheet |= q.b.sheet;
        }
        merged += k - k0 - 1;
        std::stable_sort(idx.begin(), idx.end(), [](u32 x, u32 y) { return dep[x] > dep[y]; });
        const u32 cur = part_marker(gp);
        if (!cur) break;                    // (no room: this and the rest not drawn, as a group the game had no room for)
        const u32 first = (u32)g_port_parts.size();
        for (u32 j : idx) {
            g_port_parts.push_back(parts[j]);
            g_port_verts.insert(g_port_verts.end(), verts.begin() + (size_t)j * 6, verts.begin() + (size_t)j * 6 + 6);
            g_port_half.insert(g_port_half.end(), half.begin() + (size_t)j * 6, half.begin() + (size_t)j * 6 + 6);
        }
        PortBatch b = {cur, first, (u32)idx.size(), view, pend[by[k0]].b.group};
        b.light = soft_light;
        b.sheet = sheet;
        g_port_batches.push_back(b);
        attach_direct(pend[by[k0]].tex, (float)(sum / (double)idx.size()), cur, 1);
    }
    static bool told;
    if (!told && merged) {
        told = true;
        fprintf(g_hle_log, "native: particles in their own order (2026-12-11): groups of one texture that overlap in depth drawn as one, "
                           "each sprite far to near (HP2_PARTSORT=0 off); first time: %u groups in %u batches\n", np, nc);
    }
}

// the picture between: each sprite halfway from where its particle was a frame before, as mid_particles has it, the particle known;
// its size, turn and colour as they were then (g_port_half), narrowed on the wide picture as the frame's are (narrow)
static void port_sprites_mid(const PortBatch &b, NativeDraw &d, float narrow)
{
    const u32 id = g_draw_target;
    const bool views_each = g_double_now && g_cfg.reflections == 2 && id >= 8 && id <= 13;    // the reflections as the mirror (mid_particles)
    if ((id < 1 || id > 4) && id != 7 && !views_each) return;
    u32 pack = 0;
    for (const auto &v : g_view_pack)
        if (v.target == g_target_ptr) pack = v.pack;
    const PackSeen *seen = pack ? pack_seen_known(id, pack) : nullptr;
    if (!seen) return;
    const int half_w = LW(g_target_ptr + 0x1c) / 2, half_h = LW(g_target_ptr + 0x20) / 2;
    const float z_scale = depth_scale(g_target_ptr);
    double now[16], prev[16];
    clip_matrix_d(now, seen->p, seen->q, nullptr, half_w, half_h, z_scale);
    clip_matrix_d(prev, seen->prev_p, seen->prev_q, nullptr, half_w, half_h, z_scale);
    if (d.clip[0] == 0 || d.clip[5] == 0 || d.clip[10] == 0) return;
    const auto apply = [](const double *m, const double *v, double *out) {
        for (int r = 0; r < 4; r++) out[r] = m[r] * v[0] + m[4 + r] * v[1] + m[8 + r] * v[2] + m[12 + r] * v[3];
    };
    const u32 m0 = (u32)g_frame.vertices.size();
    g_frame.vertices.resize(m0 + d.count);
    const NativeVertex *in = &g_frame.vertices[d.first];
    NativeVertex *out = &g_frame.vertices[m0];
    memcpy(out, in, d.count * sizeof(NativeVertex));
    for (u32 k = 0; k < d.count; k++) out[k].w = 1.0f;     // (MID_W's ratio: a sprite not moved below stays as the frame has it)
    u32 tracked = 0, born = 0;
    for (u32 i = 0; i < b.count; i++) {
        const MidParticle &mine = g_port_parts[b.first + i];
        const double here4[4] = {mine.x, mine.y, mine.z, 1.0};
        double was[4] = {mine.x, mine.y, mine.z, 1.0};
        const MidParticle *before = nullptr;
        size_t lo = 0, hi = g_parts_prev.size();
        while (lo < hi) {
            const size_t m = (lo + hi) / 2;
            if (g_parts_prev[m].at < mine.at) lo = m + 1;
            else hi = m;
        }
        if (lo < g_parts_prev.size() && g_parts_prev[lo].at == mine.at && g_parts_prev[lo].life >= mine.life) before = &g_parts_prev[lo];
        if (before) {
            const double mx = before->x - mine.x, my = before->y - mine.y, mz = before->z - mine.z;
            if (mx * mx + my * my + mz * mz < 9.0) was[0] += mx, was[1] += my, was[2] += mz, tracked++;    // 3 m a frame and more: another one in its slot
            else before = nullptr;
        }
        if (!before) {
            born++;
            if (mine.car)
                for (const CarMove &cm : g_car_moves)
                    if (cm.car == mine.car) {
                        for (int r = 0; r < 3; r++) was[r] = cm.move[r] * here4[0] + cm.move[4 + r] * here4[1] + cm.move[8 + r] * here4[2] + cm.move[12 + r];
                        break;
                    }
        }
        double then[4], here_now[4];
        apply(prev, was, then);
        apply(now, here4, here_now);
        const double half[4] = {0.5 * (then[0] + here_now[0]), 0.5 * (then[1] + here_now[1]), 0.5 * (then[2] + here_now[2]), 0.5 * (then[3] + here_now[3])};
        if (half[3] < 1e-6 || here_now[3] < 1e-6) continue;
        const float sx = (float)((half[0] / half[3] - here_now[0] / here_now[3]) / d.clip[0]), sy = (float)((half[1] / half[3] - here_now[1] / here_now[3]) / d.clip[5]);
        const float sz = (float)((half[2] / half[3] - here_now[2] / here_now[3]) / d.clip[10]);
        if (!(fabsf(sx) < 4096.0f && fabsf(sy) < 4096.0f)) continue;
        const size_t v0 = (size_t)i * 6, v1 = v0 + 6;     // the particle's six vertices in the draw
        // the distance now over the halfway one (kMidWFlag), and the size halfway by it; the middle: of two opposite corners (kOrder).
        // The sprite as it was halfway (g_port_half, about the same middle), else as it is now
        const float r = (float)(here_now[3] / half[3]), size = std::min(r, 1.0f);
        const float cx = 0.5f * (in[v0].x + in[v0 + 5].x), cy = 0.5f * (in[v0].y + in[v0 + 5].y);
        const bool have_h = g_port_half.size() >= ((size_t)b.first + b.count) * 6;
        const NativeVertex *h = have_h ? &g_port_half[((size_t)b.first + i) * 6] : &in[v0];
        const float hx = have_h ? 0.5f * (h[0].x + h[5].x) : cx, hy = have_h ? 0.5f * (h[0].y + h[5].y) : cy, hn = have_h ? narrow : 1.0f;
        for (size_t k = v0; k < v1; k++) {
            NativeVertex &v = out[k];
            const NativeVertex &then_v = h[k - v0];
            v.x = cx + sx + (then_v.x - hx) * hn * size;
            v.y = cy + sy + (then_v.y - hy) * size;
            v.z = std::max(0.0f, std::min(1.0f, in[k].z + sz));
            v.r = then_v.r, v.g = then_v.g, v.b = then_v.b, v.a = then_v.a;
            if (have_h) v.s = then_v.s, v.t = then_v.t;     // (the cell a frame before where it was another: kSheetFlag)
            v.w = r;
        }
    }
    d.mid_first = m0;
    d.mid_verts = true;
    d.flags |= kMidWFlag | (b.sheet ? kSheetFlag : 0u);
    g_mid_direct++;
    g_mid_sprites += b.count, g_mid_sprites_tracked += tracked, g_mid_sprites_born += born;
    if (g_mid_auditing) mid_audit(g_texture, id, MA_PARTICLES, false, (float)tracked, (float)born);
}

// the list's node of an empty packet of the port's: its sprites, drawn as the game's packet would be (add_direct)
static bool port_sprites_emit(u32 data)
{
    if (g_port_batches.empty()) return false;
    const PortBatch *b = nullptr;
    for (const PortBatch &x : g_port_batches)
        if (x.marker == data) {
            b = &x;
            break;
        }
    if (!b || !data) return false;
    if (b->gpu >= 0) return gpu_sprites_emit(*b);
    float ox, oy;
    const float w = (float)LW(g_target + 0x1c), h = (float)LW(g_target + 0x20);
    target_offset(g_target, g_mode, ox, oy);
    const float clip[16] = {2 / w, 0, 0, 0, 0, 2 / h, 0, 0, 0, 0, depth_scale(g_target), 0, -1 - 2 * ox / w, -1 - 2 * oy / h, 0, 1};
    NativeDraw d;
    memcpy(d.clip, clip, sizeof clip);
    d.first = (u32)g_frame.vertices.size();
    d.count = b->count * 6;
    g_strip_flags = 0;
    set_draw_state(d);
    d.light = -1;
    if (b->light >= 0 && (size_t)b->light < g_frame.lights.size()) d.light = b->light, d.flags = kSoft2dFlag;
    d.blend = NB_OPAQUE;
    d.blend_fix = -1;
    set_blend(d, g_texture ? LB(g_texture + 118) : 0, g_texture ? LB(g_texture + 119) : 0x80);
    const s8 k = g_texture ? lod_k(LH(g_texture + 0x72)) : 0;
    // on the wide picture a sprite is narrowed where it stands, as the game's are (unstretch_2d); not the mirror's nor the reflections'
    const u32 id = LW(g_target_ptr);
    const float f = g_frame.wide && id != 7 && id < 8 ? native_narrow() : 1.0f;
    g_frame.vertices.insert(g_frame.vertices.end(), g_port_verts.begin() + (size_t)b->first * 6, g_port_verts.begin() + ((size_t)b->first + b->count) * 6);
    NativeVertex *out = &g_frame.vertices[d.first];
    for (u32 i = 0; i < d.count; i += 6) {
        const float mid = (out[i].x + out[i + 5].x) * 0.5f;
        for (int j = 0; j < 6; j++) {
            out[i + j].k = k;
            if (f != 1.0f) out[i + j].x = mid + (out[i + j].x - mid) * f;
        }
    }
    g_frame.draws.push_back(d);
    g_by_target[g_draw_target & 15].direct++;
    g_by_target[g_draw_target & 15].target = g_target;
    if (g_double_now) port_sprites_mid(*b, g_frame.draws.back(), f);
    g_clip_new = true;
    g_port_sprites_n += b->count, g_port_groups_n++;
    return true;
}

// TEMP HP2_PARTCHECK=1 (with Particles at Advanced or High): the port's sprites are made and not drawn, and held against the game's
// packets of the same call, sprite by sprite: the middle (the game's is cut down to a whole pixel), the corners about the middle,
// the colour, the depth, the cell of the sheet. The game's are the ones drawn.
static void port_sprites_check(u32 from, u32 to)
{
    if (!g_port_checking) return;
    static u64 packets, sprites, bad_count, bad_colour, bad_depth, bad_cell, bad_middle, bad_shape, told;
    static double worst_middle, worst_shape;
    size_t batch = g_check_batches;
    for (u32 a = from; from && a + 16 <= to; batch++) {
        const u32 n = LW(a) & 0x7fff;
        if (!(LW(a) & 0x8000) || LW(a + 8) != 0x42424210 || LW(a + 12) != 0x42 || !n) {
            // not a packet: what eAttachDirectData took from the frame's memory for its own nodes lies between two of them
            a += 16;
            batch--;
            continue;
        }
        packets++;
        const PortBatch *b = batch < g_port_batches.size() ? &g_port_batches[batch] : nullptr;
        if (!b || b->count != n) {
            bad_count++;
            if (told++ < 40) fprintf(g_hle_log, "partcheck: frame %u view %u: the game's packet has %u sprites, the port's batch %d%c", g_frame_no, LW(g_fx_view), n, b ? (int)b->count : -1, 10);
        } else {
            for (u32 i = 0; i < n; i++) {
                const u32 at = a + 16 + i * 80;
                const NativeVertex *mine = &g_port_verts[((size_t)b->first + i) * 6];
                static const int kCorner[4] = {0, 1, 2, 5};
                sprites++;
                float gx[4], gy[4], gs[4], gt[4], gcx = 0, gcy = 0, mcx = 0, mcy = 0;
                for (int k = 0; k < 4; k++) {
                    memcpy(&gs[k], host(at + 16 + k * 16), 4);
                    memcpy(&gt[k], host(at + 20 + k * 16), 4);
                    const u32 xy = LW(at + 24 + k * 16);
                    gx[k] = (float)(xy & 0xffff) / 16.0f, gy[k] = (float)(xy >> 16) / 16.0f;
                    gcx += gx[k] * 0.25f, gcy += gy[k] * 0.25f;
                    mcx += mine[kCorner[k]].x * 0.25f, mcy += mine[kCorner[k]].y * 0.25f;
                }
                const u32 rgba = LW(at + 8), zw = LW(at + 28) & 0xffffff;
                const NativeVertex &m0 = mine[0];
                bool fail = false;
                const int dc = std::max(std::max(abs((int)m0.r - (int)(rgba & 255)), abs((int)m0.g - (int)(rgba >> 8 & 255))),
                                        std::max(abs((int)m0.b - (int)(rgba >> 16 & 255)), abs((int)m0.a - (int)(rgba >> 24))));
                if (dc > 1) bad_colour++, fail = true;
                if (fabsf(m0.z - (float)zw / 16777216.0f) > 1.0f / 16777216.0f) {
                    static int told_depth;
                    bad_depth++;
                    if (told_depth++ < 12) fprintf(g_hle_log, "partcheck: depth: the game's %06x, the port's %06x (shift %u)%c", zw, (u32)(m0.z * 16777216.0f), LW(g_pc_ctx->r[28].w[0] - 23440), 10);
                }
                // the port's middle is the place itself; the game's is that cut down to a whole pixel
                const double dx = mcx - gcx, dy = mcy - gcy, off = std::max(std::max(-dx, dx - 1.0), std::max(-dy, dy - 1.0));
                worst_middle = std::max(worst_middle, off);
                if (off > 0.15) bad_middle++, fail = true;
                double shape = 0;
                bool cells = true;
                for (int k = 0; k < 4; k++) {
                    int found = -1;
                    for (int j = 0; j < 4; j++)
                        if (fabsf(mine[kCorner[j]].s - gs[k]) < 1e-4f && fabsf(mine[kCorner[j]].t - gt[k]) < 1e-4f) found = j;
                    if (found < 0) {
                        cells = false;
                        continue;
                    }
                    shape = std::max(shape, (double)std::max(fabsf((mine[kCorner[found]].x - mcx) - (gx[k] - gcx)), fabsf((mine[kCorner[found]].y - mcy) - (gy[k] - gcy))));
                }
                if (!cells) bad_cell++, fail = true;
                worst_shape = std::max(worst_shape, shape);
                if (shape > 0.2) bad_shape++, fail = true;
                if (fail && told++ < 40) {
                    fprintf(g_hle_log, "partcheck: frame %u view %u sprite %u of %u: the game's %08x z %06x", g_frame_no, LW(g_fx_view), i, n, rgba, zw);
                    for (int k = 0; k < 4; k++) fprintf(g_hle_log, " (%.2f %.2f / %.3f %.3f)", gx[k], gy[k], gs[k], gt[k]);
                    fprintf(g_hle_log, "; the port's %02x%02x%02x%02x z %06x", m0.a, m0.b, m0.g, m0.r, (u32)(m0.z * 16777216.0f));
                    for (int k = 0; k < 4; k++) fprintf(g_hle_log, " (%.2f %.2f / %.3f %.3f)", mine[kCorner[k]].x, mine[kCorner[k]].y, mine[kCorner[k]].s, mine[kCorner[k]].t);
                    fputc(10, g_hle_log);
                }
            }
        }
        a += 16 + n * 80;
    }
    if (g_port_batches.size() > g_check_batches) {
        if (batch < g_port_batches.size()) {
            bad_count += g_port_batches.size() - batch;
            if (told++ < 40) fprintf(g_hle_log, "partcheck: frame %u view %u: %zu batches of the port's with no packet of the game's%c", g_frame_no, LW(g_fx_view), g_port_batches.size() - batch, 10);
        }
        g_port_batches.resize(g_check_batches);
        g_port_verts.resize(g_check_verts);
        g_port_half.resize(g_check_verts);
        g_port_parts.resize(g_check_parts);
    }
    static u32 last;
    if (g_frame_no >= last + 600 && packets) {
        last = g_frame_no;
        fprintf(g_hle_log, "partcheck: %llu packets, %llu sprites; unlike: %llu packets by their count, sprites: %llu colour, %llu depth, %llu cell, %llu middle (worst %.3f), %llu shape (worst %.3f)%c",
                (unsigned long long)packets, (unsigned long long)sprites, (unsigned long long)bad_count, (unsigned long long)bad_colour, (unsigned long long)bad_depth,
                (unsigned long long)bad_cell, (unsigned long long)bad_middle, worst_middle, (unsigned long long)bad_shape, worst_shape, 10);
    }
}

u32 native_particles_begin(Ctx &c);
bool native_particles_draw(Ctx &c)
{
    static const bool check = getenv("HP2_PARTCHECK") && atoi(getenv("HP2_PARTCHECK")) == 1;
    g_port_checking = false;
    if (particles_level() < 1) return false;
    g_pc_ctx = &c;
    const u32 system = c.r[4].w[0], view = c.r[5].w[0];
    if (!system || !view) return false;
    if (check) {
        g_port_checking = true;
        g_check_batches = (u32)g_port_batches.size(), g_check_verts = (u32)g_port_verts.size(), g_check_parts = (u32)g_port_parts.size();
        port_sprites_build(c, system, view, false);
        return false;
    }
    if (particles_level() >= 2) {
        gpu_build(c, system, view);         // High: the port's own particles, the shader's work
        return true;
    }
    native_particles_begin(c);              // the particles' places this frame, for the picture between the next two
    port_sprites_build(c, system, view, true);
    return true;
}

// ---- Particles: High: the port's own particles, the GPU's work (the user, 2026-11-14) ---------------------------------
// The game's particles stay the game's at every level, pools and all; at High they are simply not drawn. The port keeps particles
// of its own beside them:
//  - born by the game's own code. After an emitter has given the game its particles (TriggerEmitter, 0x127700) the same function
//    runs once more for the port (gpu_emit): with the port's own seed and countdown for that emitter in place of the game's, twice
//    the time to cover (twice the particles) and twice the far limit, into a system and two pools that are the port's, in the PC's
//    memory past the game's 32 MB. What it made there is taken as the port's new particles, and every word of the game's that
//    call touched (the emitter's seed, countdown and group, the far limit, the two pools' addresses, the registers) is put back;
//  - kept as it was born and nothing more: place, direction and speed, life, angle, the frame of its sheet, and the system's
//    clock then (the game's 1/1024 s, counted as DoTimeStep counts them). Six vertices carry that (gpu_add: NativeVertex's
//    fields under other names) and the vertex shader does the rest for each picture (native.vert, particle()): the game's steps
//    from its birth to the picture's time, its age, size, spin, colour and frame, where the view has it, the sprite's corner.
//    The picture between two steps is the same particles at another time: nothing to pair, nothing kept from the frame before;
//  - the game's step rounds: after each one the speed is cut to a word and the direction to three bytes (0x128c4c on), and that
//    is most of why its smoke slows down as it does. The shader takes the very steps the game took since the particle's birth,
//    each of the length DoTimeStep was given, with the same cuts: the clock keeps the lengths of the last 2048 (GpuClock::steps)
//    and the frame carries them among its lights (gpu_table);
//  - what the shader needs of the view and of the emitter is a block among the frame's lights (gpu_block: two of them), one for
//    each group a view shows: the view's matrices as RenderEffects uses them, now and a step before, the emitter's two curves
//    and constants, the clock now and a step before, the car's way for the particles that go with their car (MotionLive);
//  - the game still sorts: an empty packet is attached for each group a view shows, with the group's depth, as at Advanced.
// Leaving High drops the port's particles. Nothing of the game's was changed for them, so there is nothing to put back.
static const u32 kGpuSteps = 2048;                  // the steps a clock remembers: 34 s of sixtieths, more than a particle lives
static const u32 kGpuMost = 24000;                  // the port's particles at once
static const u32 kPartFlag = 0x10000;               // NativeDraw::flags: native.vert's PARTICLE. Above the strips' own 16 bits (vi07): a car's
                                                    // glass has 0xc180 there, and 0x8000 for this made the shader take glass for particles
static const u32 kGpuArenaOff = 0x0C800000, kGpuArenaBytes = 0x40000;       // past the draw table's (kDrawTableOff)
static const u32 kGpuArena = EXT_BASE + kGpuArenaOff;
static const u32 kGpuPoolP = kGpuArena, kGpuPoolG = kGpuArena + 0x40, kGpuSystem = kGpuArena + 0x80;
static const u32 kGpuGroups = kGpuArena + 0x200, kGpuParts = kGpuArena + 0x400;
static const u32 kGpuArenaParts = 4096, kGpuArenaGroups = 8;

struct GpuPart {
    u32 birth, life;                        // the clock then; its ticks to live
};
struct GpuGroup {
    u32 id;                                 // its own, never 0: an emitter knows its last group by it (GpuSeed::last)
    u32 system, emitter, car, ed;
    bool follows;                           // MotionLive on a car: its particles go with the car, each by its share
    double way[3], way_shown[3], way_prev[3];       // the car's way since the group began: now, as this frame shows it, the frame before
    std::vector<GpuPart> parts;
    std::vector<NativeVertex> verts;        // six a particle
    double sum[3], sum_share;               // of its particles: their places at birth (less their share of the car's way till then), and
                                            // their shares: the middle of them all, for the game's sort (gpu_build)
    u32 frame, frame_first;                 // its vertices are in the frame g_frame_no + 1 == frame, from there
};
struct GpuClock {
    u32 system, ticks, shown, prev;         // now; as this frame shows it; as the frame before did
    u32 count, fresh, since;                // steps in all; since a frame was last shown; of those the frame now shown has
    u32 frame;                              // the table is among the lights of the frame g_frame_no + 1 == frame, at `light`
    int light;
    float steps[kGpuSteps];                 // the lengths DoTimeStep was given, in seconds: steps[(count - 1 - n) % kGpuSteps] is n steps back
};
struct GpuSeed {
    u32 seed, countdown;                    // AcidEmitter's RandomSeed and EmissionCountdown, the port's
    u32 last;                               // and its LastActiveGroup: a GpuGroup's id, 0 none
};
struct GpuView {
    u32 frame;
    bool has;
    float clip[16], screen[16], zrow[4], focal, p_clip[16], p_screen[16], p_zrow[4], p_focal;
};
static std::vector<GpuGroup> g_gpu_groups;
static GpuClock g_gpu_clocks[4];
static u32 g_gpu_clocks_n;
static std::unordered_map<u32, GpuSeed> g_gpu_emitters;
static GpuView g_gpu_views[16];
static u32 g_gpu_total;
static u64 g_gpu_born, g_gpu_drawn, g_gpu_draws, g_gpu_full;

static GpuClock &gpu_clock(u32 system)
{
    for (u32 i = 0; i < g_gpu_clocks_n; i++)
        if (g_gpu_clocks[i].system == system) return g_gpu_clocks[i];
    GpuClock &k = g_gpu_clocks[g_gpu_clocks_n < 4 ? g_gpu_clocks_n++ : 3];
    memset(&k, 0, sizeof k);
    k.system = system;
    return k;
}

static void gpu_forget(u32 system = 0)      // the port's particles, all of them or one system's
{
    if (!system) {
        g_gpu_groups.clear();
        g_gpu_emitters.clear();
        g_gpu_total = 0;
        return;
    }
    size_t w = 0;
    for (size_t i = 0; i < g_gpu_groups.size(); i++) {
        if (g_gpu_groups[i].system == system) {
            g_gpu_total -= (u32)g_gpu_groups[i].parts.size();
            continue;
        }
        if (w != i) g_gpu_groups[w] = std::move(g_gpu_groups[i]);
        w++;
    }
    g_gpu_groups.resize(w);
}

// a pool of the port's as SlotPool::Malloc and Free know one (0x258200, 0x258238): the free slots chained from +16, the counts at
// +24 and +28; flags 0, so it neither grows nor clears. The first `used` slots get their links again.
static void gpu_pool_reset(u32 pool, u32 slots, u32 size, u32 n, u32 used)
{
    for (u32 i = 0; i < used && i < n; i++) SW(slots + i * size, i + 1 < n ? slots + (i + 1) * size : 0);
    SW(pool + 16, slots), SW(pool + 20, 0), SW(pool + 24, 0), SW(pool + 28, 0), SW(pool + 36, n), SW(pool + 40, size), SW(pool + 44, n);
}

static bool gpu_arena()
{
    static const bool ok = ext_commit(kGpuArenaOff, kGpuArenaBytes);
    static bool made;
    if (ok && !made) {
        made = true;
        memset(host(kGpuArena), 0, kGpuArenaBytes);
        gpu_pool_reset(kGpuPoolP, kGpuParts, 32, kGpuArenaParts, kGpuArenaParts);
        gpu_pool_reset(kGpuPoolG, kGpuGroups, 32, kGpuArenaGroups, kGpuArenaGroups);
    }
    return ok;
}

// The group an emitter's new particles go into, by the game's own rule (TriggerEmitter, 0x1278f0 on): the emitter's last group
// while that is this car's, else a new one, which is then its last. An emitter is one for all the cars (the dust is one, the
// tyres' smoke another), so with several cars raising dust each call makes a new group: many small ones, a car's dust of a moment
// each, and the game sorts every one by its own depth among the rest that is transparent. Till 2026-11-17 the port had one group
// for all an emitter ever gave a car: the car's whole trail of dust and its whole trail of smoke, two groups with nearly one depth
// that changed places as wholes from frame to frame (the user: "the smoke of the dust and of the wheels race each other").
static const u32 kGpuGroupsMost = 400;      // the game's pool of groups (afxInit): none past it
static u32 g_gpu_group_ids;
static GpuGroup *gpu_group(GpuSeed &mine, u32 system, u32 emitter, u32 car, u32 ed)
{
    if (mine.last)
        for (GpuGroup &g : g_gpu_groups)
            if (g.id == mine.last) {
                if (g.car == car && g.ed == ed && g.system == system && g.emitter == emitter) return &g;
                break;
            }
    if (g_gpu_groups.size() >= kGpuGroupsMost) return nullptr;
    g_gpu_groups.emplace_back();
    GpuGroup &g = g_gpu_groups.back();
    if (!++g_gpu_group_ids) ++g_gpu_group_ids;
    g.id = mine.last = g_gpu_group_ids;
    g.system = system, g.emitter = emitter, g.car = car, g.ed = ed;
    float inherit;
    memcpy(&inherit, host(ed + 80), 4);
    g.follows = (s8)LB(ed + 30) && car && inherit > 0;      // DoTimeStep, 0x128a44 on
    for (int i = 0; i < 3; i++) g.way[i] = g.way_shown[i] = g.way_prev[i] = 0;
    g.sum[0] = g.sum[1] = g.sum[2] = g.sum_share = 0;
    g.frame = g.frame_first = 0;
    return &g;
}

// an AcidParticle the game's code has just made, as one of the port's
static void gpu_add(GpuGroup &g, u32 p, u32 birth, u32 gp)
{
    const s32 life = (s16)LH(p + 8);
    if (life <= 0) return;
    float pos[3];
    memcpy(pos, host(p + 16), 12);
    const u32 inherit = LB(p + 14), angle = LH(p + 10);
    if (g.follows) {
        float share;
        memcpy(&share, host(gp - 32084), 4);                // 1 / 255
        for (int i = 0; i < 3; i++) pos[i] -= (float)(g.way[i] * (double)((float)inherit * share));
        g.sum_share += (double)inherit * (1.0 / 255.0);
    }
    for (int i = 0; i < 3; i++) g.sum[i] += (double)pos[i];
    NativeVertex v = NativeVertex{};
    v.x = pos[0], v.y = pos[1], v.z = pos[2];
    v.s = (float)(birth & 0xffff), v.t = (float)life, v.w = (float)LH(p + 12);
    v.r = (u8)angle, v.g = (u8)(angle >> 8), v.b = (u8)inherit, v.a = LB(p + 31);
    v.nx = (s8)LB(p + 28), v.ny = (s8)LB(p + 29), v.nz = (s8)LB(p + 30);
    static const s8 kOrder[6] = {0, 1, 2, 1, 2, 3};
    for (s8 corner : kOrder) {
        v.k = corner;
        g.verts.push_back(v);
    }
    g.parts.push_back(GpuPart{birth, (u32)life});
    g_gpu_total++, g_gpu_born++;
}

// TriggerEmitter once more, for the port. `in` is the call as the game made it; c is as the game's own call left it.
static void gpu_emit(Ctx &c, const Ctx &in, void (*orig)(Ctx &))
{
    const u32 system = in.r[4].w[0], emitter = in.r[5].w[0], gp = in.r[28].w[0];
    const u32 ed = emitter ? LW(emitter + 28) : 0;
    if (!system || !ed || !gpu_arena()) return;
    if (g_gpu_total >= kGpuMost) {
        g_gpu_full++;
        return;
    }
    GpuSeed &mine = g_gpu_emitters[emitter];
    if (!mine.seed) mine.seed = (LW(emitter + 36) * 0x9e3779b1u) | 1, mine.countdown = 0, mine.last = 0;     // never 0: that one is drawn from the game's
    const Ctx out = c;
    const u32 was_seed = LW(emitter + 36), was_count = LW(emitter + 24), was_group = LW(emitter + 32), was_far = LW(ed + 128);
    const u32 was_parts = LW(gp - 23528), was_groups = LW(gp - 23524);
    // the port's system: the game's interest points (+16: where the cameras are), and no groups
    memcpy(host(kGpuSystem), host(system), 96);
    SW(kGpuSystem, kGpuSystem), SW(kGpuSystem + 4, kGpuSystem), SW(kGpuSystem + 8, kGpuSystem + 8), SW(kGpuSystem + 12, kGpuSystem + 8);
    SW(emitter + 36, mine.seed), SW(emitter + 24, mine.countdown), SW(emitter + 32, 0);
    float far_limit;
    memcpy(&far_limit, &was_far, 4);
    far_limit *= kPartFar;
    u32 far_bits;
    memcpy(&far_bits, &far_limit, 4);
    SW(ed + 128, far_bits);
    SW(gp - 23528, kGpuPoolP), SW(gp - 23524, kGpuPoolG);
    c = in;
    c.r[4].d[0] = (u64)(s64)(s32)kGpuSystem;
    c.f[12].f = in.f[12].f * kPartDensity;
    orig(c);
    mine.seed = LW(emitter + 36), mine.countdown = LW(emitter + 24);
    const u32 birth = gpu_clock(system).ticks;
    for (u32 group = LW(kGpuSystem), gn = 0; group && group != kGpuSystem && gn < kGpuArenaGroups; group = LW(group), gn++) {
        const u32 list = group + 20;
        GpuGroup *mine_group = nullptr;
        for (u32 p = LW(list), n = 0; p && p != list && n < kGpuArenaParts && g_gpu_total < kGpuMost; p = LW(p), n++) {
            if (!mine_group) mine_group = gpu_group(mine, system, emitter, LW(group + 16), LW(group + 8));
            if (!mine_group) break;         // no group left, as the game's pool of them runs out
            gpu_add(*mine_group, p, birth, gp);
        }
    }
    SW(emitter + 36, was_seed), SW(emitter + 24, was_count), SW(emitter + 32, was_group), SW(ed + 128, was_far);
    SW(gp - 23528, was_parts), SW(gp - 23524, was_groups);
    gpu_pool_reset(kGpuPoolP, kGpuParts, 32, kGpuArenaParts, LW(kGpuPoolP + 28));
    gpu_pool_reset(kGpuPoolG, kGpuGroups, 32, kGpuArenaGroups, LW(kGpuPoolG + 28));
    c = out;
}

void native_hot_TriggerEmitter(Ctx &c, void (*orig)(Ctx &));     // the named C++ one (native_phys.cpp) or the generated one
static void (*g_trigger_orig)(Ctx &);
static void trigger_body(Ctx &c) { native_hot_TriggerEmitter(c, g_trigger_orig); }

void HOOK_TriggerEmitter__16AcidEffectSystemP11AcidEmitterfP3Car(Ctx &c, void (*orig)(Ctx &))
{
    g_trigger_orig = orig;
    if (particles_level() < 2) {
        trigger_body(c);
        return;
    }
    const Ctx in = c;
    trigger_body(c);                        // the game's own, as at every level
    gpu_emit(c, in, trigger_body);
}

// the game's step for one particle as the shader takes it (native.vert, particle()): for HP2_PARTCHECK=2
static void gpu_step(float pos[3], int d[3], int &sp, float gravity, float drag, float c127, float dt)
{
    float v[3], l = 0;
    const float mag = (float)sp * (1.0f / 128.0f) * c127;
    for (int i = 0; i < 3; i++) {
        v[i] = (float)d[i] * mag;
        float acc = (v[i] < 0 ? 1.0f : v[i] > 0 ? -1.0f : 0.0f) * drag * (v[i] * v[i]);
        if (i == 2) acc -= gravity;
        v[i] += acc * dt;
        pos[i] += v[i] * dt;
        l += v[i] * v[i];
    }
    l = sqrtf(l);
    sp = (int)(l * 128.0f) & 0xffff;
    for (int i = 0; i < 3; i++) d[i] = l > 0 ? (int)(v[i] * (1.0f / l) * 127.0f) : 0;
}

// TEMP HP2_PARTCHECK=2: the shader's step held against the game's own particles, each from where it was first seen: after every
// step of the game's, where the port's steps have it and where the game does, and whether its speed and direction are the game's
static void gpu_check_motion(u32 system, u32 gp, float elapsed)
{
    struct Track {
        float pos[3], way[3];
        int d[3], sp;
        s32 life;
        u32 stamp, system;
    };
    static std::unordered_map<u32, Track> tracks;
    static std::unordered_map<u32, u32> stamps;         // each system's own count of steps
    u32 &stamp = stamps[system];
    static u64 steps, off_state, started;
    static double worst, sum;
    static float worst_at[8], least = 1e9f, most;
    stamp++;
    if (elapsed < least) least = elapsed;
    if (elapsed > most) most = elapsed;
    float c127, share;
    memcpy(&c127, host(gp - 32088), 4);
    memcpy(&share, host(gp - 32084), 4);
    u32 groups = 0;
    for (u32 group = LW(system); group && group != system && groups < 8192; group = LW(group), groups++) {
        const u32 ed = LW(group + 8), car = LW(group + 16), list = group + 20;
        if (!ed) continue;
        float gravity, drag, inherit, vel[3] = {0, 0, 0};
        memcpy(&gravity, host(ed + 132), 4);
        memcpy(&drag, host(ed + 136), 4);
        memcpy(&inherit, host(ed + 80), 4);
        const bool follows = (s8)LB(ed + 30) && car && inherit > 0;
        if (follows) memcpy(vel, host(car + 112), 12);
        u32 n = 0;
        for (u32 p = LW(list); p && p != list && n < 16384; p = LW(p), n++) {
            const s32 life = (s16)LH(p + 8);
            float now[3];
            memcpy(now, host(p + 16), 12);
            auto it = tracks.find(p);
            if (it != tracks.end() && it->second.stamp + 1 == stamp && life < it->second.life) {
                Track &t = it->second;
                gpu_step(t.pos, t.d, t.sp, gravity, drag, c127, elapsed);
                if (follows)
                    for (int i = 0; i < 3; i++) t.way[i] += elapsed * vel[i] * ((float)LB(p + 14) * share);
                double e = 0;
                for (int i = 0; i < 3; i++) e += ((double)t.pos[i] + t.way[i] - now[i]) * ((double)t.pos[i] + t.way[i] - now[i]);
                e = sqrt(e);
                steps++, sum += e;
                if (e > worst) {
                    worst = e;
                    worst_at[0] = gravity, worst_at[1] = drag, worst_at[2] = (float)t.sp, worst_at[3] = (float)LH(p + 12), worst_at[4] = (float)follows;
                    worst_at[5] = elapsed;
                }
                if (t.sp != (int)LH(p + 12) || t.d[0] != (s8)LB(p + 28) || t.d[1] != (s8)LB(p + 29) || t.d[2] != (s8)LB(p + 30)) off_state++;
                t.life = life, t.stamp = stamp;
                continue;
            }
            Track t;
            memcpy(t.pos, now, 12);
            t.way[0] = t.way[1] = t.way[2] = 0;
            t.d[0] = (s8)LB(p + 28), t.d[1] = (s8)LB(p + 29), t.d[2] = (s8)LB(p + 30);
            t.sp = LH(p + 12);
            t.life = life, t.stamp = stamp, t.system = system;
            tracks[p] = t;
            started++;
        }
    }
    if (stamp % 600 == 0) {
        for (auto it = tracks.begin(); it != tracks.end();) it = it->second.system == system && it->second.stamp + 2 < stamp ? tracks.erase(it) : std::next(it);
        fprintf(g_hle_log, "partcheck: motion: %llu steps of %llu particles held against the game's: %.6f m apart on average, %.6f at worst "
                           "(gravity %.3f drag %.3f, speed %.0f against the game's %.0f, with its car %.0f, the step %.6f s); %llu steps with the speed or "
                           "the direction not the game's; the game's steps were %.6f to %.6f s%c",
                (unsigned long long)steps, (unsigned long long)started, steps ? sum / (double)steps : 0.0, worst, worst_at[0], worst_at[1], worst_at[2],
                worst_at[3], worst_at[4], worst_at[5], (unsigned long long)off_state, least, most, 10);
    }
}

// AcidEffectSystem::DoTimeStep(float) (phase.cpp): the system's clock and its steps, the cars' ways, and the port's particles whose
// time was up a step ago (one that ends in this step is still on its way there in the picture between)
void native_particles_step(Ctx &c, void (*orig)(Ctx &))
{
    static const bool check = getenv("HP2_PARTCHECK") && atoi(getenv("HP2_PARTCHECK")) == 2;
    const u32 system = c.r[4].w[0], gp = c.r[28].w[0];
    const float elapsed = c.f[12].f;
    orig(c);                                // its automatic emitters give in there, at the clock before this step
    if (!system) return;
    const s32 ticks = part_int(elapsed * 1024.0f);      // as the game counts a particle's life down (0x128750)
    if (ticks <= 0) return;
    if (check) gpu_check_motion(system, gp, elapsed);
    if (particles_level() < 2) return;
    GpuClock &k = gpu_clock(system);
    const u32 before = k.ticks;
    k.steps[k.count++ % kGpuSteps] = elapsed;
    k.fresh++;
    k.ticks += (u32)ticks;
    size_t kept = 0;
    for (size_t gi = 0; gi < g_gpu_groups.size(); gi++) {
        GpuGroup &g = g_gpu_groups[gi];
        if (g.system == system) {
            if (g.follows) {
                float vel[3];
                memcpy(vel, host(g.car + 112), 12);
                for (int i = 0; i < 3; i++) g.way[i] += (double)(elapsed * vel[i]);
            }
            size_t w = 0;
            for (size_t i = 0; i < g.parts.size(); i++) {
                if (before - g.parts[i].birth >= g.parts[i].life) {
                    const NativeVertex &gone = g.verts[i * 6];
                    g.sum[0] -= (double)gone.x, g.sum[1] -= (double)gone.y, g.sum[2] -= (double)gone.z;
                    if (g.follows) g.sum_share -= (double)gone.b * (1.0 / 255.0);
                    continue;
                }
                if (w != i) {
                    g.parts[w] = g.parts[i];
                    memcpy(&g.verts[w * 6], &g.verts[i * 6], 6 * sizeof(NativeVertex));
                }
                w++;
            }
            g_gpu_total -= (u32)(g.parts.size() - w);
            g.parts.resize(w);
            g.verts.resize(w * 6);
            if (!w) continue;
        }
        if (kept != gi) g_gpu_groups[kept] = std::move(g);
        kept++;
    }
    g_gpu_groups.resize(kept);
}

// AcidEffectSystem::KillAllActiveEffects (0x1276a8): the port's go with the game's
void HOOK_KillAllActiveEffects__16AcidEffectSystem(Ctx &c, void (*orig)(Ctx &))
{
    const u32 system = c.r[4].w[0];
    orig(c);
    gpu_forget(system);
}

// a frame is about to be shown: what it shows of the clocks and the ways, and what the frame before did
static void gpu_frame()
{
    if (particles_level() < 2) {
        if (!g_gpu_groups.empty() || !g_gpu_emitters.empty()) gpu_forget();
        return;
    }
    for (u32 i = 0; i < g_gpu_clocks_n; i++) {
        GpuClock &k = g_gpu_clocks[i];
        k.prev = k.shown, k.shown = k.ticks;
        k.since = k.fresh, k.fresh = 0;
    }
    for (GpuGroup &g : g_gpu_groups)
        for (int i = 0; i < 3; i++) g.way_prev[i] = g.way_shown[i], g.way_shown[i] = g.way[i];
    if (g_frame_no % 600 == 0 && getenv("HP2_NATIVELOG"))
        fprintf(g_hle_log, "native: particles on the GPU: %u alive in %zu groups; %llu born, %llu drawn in %llu draws so far; %llu times an emitter was "
                           "refused for want of room%c",
                g_gpu_total, g_gpu_groups.size(), (unsigned long long)g_gpu_born, (unsigned long long)g_gpu_drawn, (unsigned long long)g_gpu_draws,
                (unsigned long long)g_gpu_full, 10);
}

// the clock's steps among the frame's lights, the latest first: once a frame. The light they start at, -1: no room.
static int gpu_table(GpuClock &k)
{
    if (k.frame == g_frame_no + 1) return k.light;
    static const u32 kLights = (kGpuSteps / 4 + 21) / 22;
    const int at = (int)g_frame.lights.size();
    k.frame = g_frame_no + 1;
    k.light = -1;
    if (at + kLights > kNativeLightsMost) return -1;    // the most a frame may have (native.h)
    g_frame.lights.resize((size_t)at + kLights);
    float *q = &g_frame.lights[at].q[0][0];
    memset(q, 0, kLights * sizeof(NativeLight));
    const u32 have = k.count < kGpuSteps ? k.count : kGpuSteps;
    for (u32 n = 0; n < have; n++) q[n] = k.steps[(k.count - 1 - n) % kGpuSteps];
    return k.light = at;
}

// the block the shader reads for a group in a view: two of the frame's lights, 44 quads (native.vert, particle(): L[b + ...])
static int gpu_block(const GpuView &v, GpuClock &k, const GpuGroup &g, u32 gp)
{
    const int table = gpu_table(k);
    if (table < 0) return -1;
    const int at = (int)g_frame.lights.size();
    if (at + 2 > kNativeLightsMost) return -1;          // the most a frame may have (native.h)
    g_frame.lights.resize((size_t)at + 2);
    float *q = &g_frame.lights[at].q[0][0];
    memset(q, 0, 2 * sizeof(NativeLight));
    const u32 ed = g.ed;
    memcpy(q, v.p_clip, 64), memcpy(q + 16, v.p_screen, 64), memcpy(q + 32, v.p_zrow, 16);
    memcpy(q + 36, v.clip, 64), memcpy(q + 52, v.screen, 64), memcpy(q + 68, v.zrow, 16);
    memcpy(q + 72, host(ed + 256), 64);     // ColourBasis
    memcpy(q + 88, host(ed + 320), 64);     // ExtraBasis: the size, the spin
    float max_px, far_limit;
    memcpy(&max_px, host(ed + 140), 4);
    memcpy(&far_limit, host(ed + 128), 4);
    q[104] = v.p_focal, q[105] = v.focal, q[106] = max_px == 0 ? 512.0f : max_px, q[107] = far_limit * kPartFar;
    memcpy(q + 108, host(ed + 56), 4);      // Life
    memcpy(q + 109, host(ed + 132), 8);     // Gravity, Drag
    q[111] = 1;                             // how much narrower on the wide picture: gpu_sprites_emit
    const s32 fps = (s8)LB(ed + 27);
    const u32 pow_w = LB(ed + 25) & 31, pow_h = LB(ed + 26) & 31;
    q[112] = (float)(k.prev & 0xffff), q[113] = (float)(s32)(k.shown - k.prev);
    q[114] = fps ? (float)part_int(1.0f / (float)fps * 1024.0f) : 0.0f;         // DoTimeStep, 0x1289e0 on: the sheet's ticks a frame
    q[115] = (float)((1u << pow_w << pow_h) - 1);
    q[116] = (float)pow_w, q[117] = (float)pow_h, q[118] = (float)(LW(gp - 23440) & 31), q[119] = 0;   // TEX1's K: gpu_sprites_emit
    if (g.follows)
        for (int i = 0; i < 3; i++) q[120 + i] = (float)g.way_prev[i], q[124 + i] = (float)g.way_shown[i];
    memcpy(q + 123, host(gp - 32080), 4);   // an angle's unit in radians
    memcpy(q + 127, host(gp - 32076), 4);   // a quarter turn
    q[128] = (float)(table * 22), q[129] = (float)(k.count < kGpuSteps ? k.count : kGpuSteps), q[130] = (float)k.since;
    memcpy(q + 131, host(gp - 32088), 4);   // 1 / 127
    memcpy(q + 132, host(gp - 32084), 4);   // 1 / 255
    return at;
}

// One view's groups of the port's particles: a block and an empty packet for each it shows, by RenderEffects' rules for a group
// (part_group_shown). The particles themselves are not looked at here: the shader finds which of them the view has.
static void gpu_build(Ctx &c, u32 system, u32 view)
{
    const u32 gp = c.r[28].w[0];
    const u32 view_id = LW(view), camera = LW(view + 56);
    const u32 a_view = LW(view + 68), a_clip = LW(view + 72), a_screen = LW(view + 76);
    if (!camera || !a_view || !a_clip || !a_screen) return;
    GpuView &v = g_gpu_views[view_id & 15];
    if (v.frame != g_frame_no + 1) {
        const bool follows = v.has && v.frame == g_frame_no;        // it was drawn the frame before
        if (follows) memcpy(v.p_clip, v.clip, 64), memcpy(v.p_screen, v.screen, 64), memcpy(v.p_zrow, v.zrow, 16), v.p_focal = v.focal;
        float m_view[16];
        memcpy(m_view, host(a_view), 64);
        memcpy(v.clip, host(a_clip), 64);
        memcpy(v.screen, host(a_screen), 64);
        for (int i = 0; i < 4; i++) v.zrow[i] = m_view[i * 4 + 2];
        const float tangent = tanf((float)(LH(camera + 132) >> 1) * (6.28318530718f / 65536.0f));
        v.focal = tangent == 0 ? 10.0f : (float)((s32)LW(gp - 25108) >> 1) / tangent;       // CalculateH, 0x104448
        bool cut = !follows;
        if (follows) {                      // another camera: no way from the one to the other (as pack_seen has it)
            float differ = 0, size = 0;
            for (int i = 0; i < 16; i++) differ += fabsf(v.screen[i] - v.p_screen[i]), size += fabsf(v.screen[i]);
            cut = differ > size * 0.25f;
        }
        if (cut) memcpy(v.p_clip, v.clip, 64), memcpy(v.p_screen, v.screen, 64), memcpy(v.p_zrow, v.zrow, 16), v.p_focal = v.focal;
        v.frame = g_frame_no + 1, v.has = true;
    }
    const u32 hidden = LW(camera + 444);
    const u32 only = (s8)LB(system + 77) ? LW(system + 64) : 0;
    GpuClock &k = gpu_clock(system);
    for (size_t gi = 0; gi < g_gpu_groups.size(); gi++) {
        GpuGroup &g = g_gpu_groups[gi];
        if (g.system != system || g.parts.empty()) continue;
        if (!part_group_shown(g.car, g.ed, view_id, camera, hidden)) continue;
        const u32 tex = LW(g.ed + 20);
        if (!tex) continue;
        if (only && g.emitter != only) continue;
        // The group's depth for the game's sort. It has to be steady: a wide emitter's newest particle is born anywhere in its
        // volume, and by its place the groups changed places with each other and with what else is transparent from one frame to
        // the next (the user, 2026-11-15: smoke that flickers, the lava's glow through it). The game has the mean depth of the
        // particles the view shows, and so it is here (2026-11-17), by where each was born and its share of the car's way: those
        // inside the view; none there, those ahead of it within the emitter's reach. The middle of them all, as it was, had the
        // half of a long trail that is behind the camera or past the reach in it, and stood far from the smoke on the picture.
        // None ahead at all: the middle of them all, and nowhere near the view is not this view's
        float far_limit;
        memcpy(&far_limit, host(g.ed + 128), 4);
        const float reach = far_limit * kPartFar;
        double in_sum = 0, ahead_sum = 0;
        u32 in_n = 0, ahead_n = 0;
        for (size_t i = 0; i < g.verts.size(); i += 6) {
            const NativeVertex &p = g.verts[i];
            float at[3] = {p.x, p.y, p.z};
            if (g.follows) {
                const double share = (double)p.b * (1.0 / 255.0);
                for (int a = 0; a < 3; a++) at[a] += (float)(g.way_shown[a] * share);
            }
            const float d = v.zrow[0] * at[0] + v.zrow[1] * at[1] + v.zrow[2] * at[2] + v.zrow[3];
            if (!(d > 0 && d < reach)) continue;
            ahead_sum += (double)d, ahead_n++;
            const float cx = v.clip[0] * at[0] + v.clip[4] * at[1] + v.clip[8] * at[2] + v.clip[12];
            const float cy = v.clip[1] * at[0] + v.clip[5] * at[1] + v.clip[9] * at[2] + v.clip[13];
            const float cw = v.clip[3] * at[0] + v.clip[7] * at[1] + v.clip[11] * at[2] + v.clip[15];
            if (fabsf(cx) <= fabsf(cw) && fabsf(cy) <= fabsf(cw)) in_sum += (double)d, in_n++;
        }
        float depth;
        if (in_n) {
            depth = (float)(in_sum / (double)in_n);
        } else if (ahead_n) {
            depth = (float)(ahead_sum / (double)ahead_n);
        } else {
            float mid[3];
            for (int i = 0; i < 3; i++) mid[i] = (float)((g.sum[i] + g.way_shown[i] * g.sum_share) / (double)g.parts.size());
            depth = v.zrow[0] * mid[0] + v.zrow[1] * mid[1] + v.zrow[2] * mid[2] + v.zrow[3];
            if (!(depth > -150.0f && depth < reach + 150.0f)) continue;
        }
        const u32 marker = part_marker(gp);
        if (!marker) break;
        const int light = gpu_block(v, k, g, gp);
        if (light < 0) break;
        PortBatch b = {marker, 0, (u32)g.parts.size(), view, 0};
        b.gpu = (int)gi, b.light = light;
        g_port_batches.push_back(b);
        // the key of the game's sort is the game's own: the group's mean depth, as it is (for a day, 2026-11-17, a car's groups
        // went in under one key in one order; it was not what made them flicker, and it was not the game's way)
        float key = depth;
        if (!(key > -1.0e9f && key < 1.0e9f)) key = 0;
        attach_direct(tex, key, marker, 1);
    }
}

// the list's node of a group of the port's own particles: one draw of its vertices, which the shader makes sprites of
static bool gpu_sprites_emit(const PortBatch &b)
{
    if ((size_t)b.gpu >= g_gpu_groups.size()) return true;
    GpuGroup &g = g_gpu_groups[b.gpu];
    if (g.verts.empty()) return true;
    if (g.frame != g_frame_no + 1) {        // its vertices go into the frame once, whatever views show it
        g.frame = g_frame_no + 1;
        g.frame_first = (u32)g_frame.vertices.size();
        g_frame.vertices.insert(g_frame.vertices.end(), g.verts.begin(), g.verts.end());
    }
    float ox, oy;
    const float w = (float)LW(g_target + 0x1c), h = (float)LW(g_target + 0x20);
    target_offset(g_target, g_mode, ox, oy);
    const float clip[16] = {2 / w, 0, 0, 0, 0, 2 / h, 0, 0, 0, 0, depth_scale(g_target), 0, -1 - 2 * ox / w, -1 - 2 * oy / h, 0, 1};
    NativeDraw d;
    memcpy(d.clip, clip, sizeof clip);
    d.first = g.frame_first;
    d.count = (u32)g.verts.size();
    g_strip_flags = 0;
    set_draw_state(d);
    d.flags = kPartFlag;
    d.light = b.light;
    d.blend = NB_OPAQUE;
    d.blend_fix = -1;
    set_blend(d, g_texture ? LB(g_texture + 118) : 0, g_texture ? LB(g_texture + 119) : 0x80);
    // on the wide picture a sprite is narrowed where it stands, as the game's are; not the mirror's nor the reflections'
    const u32 id = LW(g_target_ptr);
    float *q = &g_frame.lights[b.light].q[0][0];
    q[111] = g_frame.wide && id != 7 && id < 8 ? native_narrow() : 1.0f;
    q[119] = g_texture ? (float)lod_k(LH(g_texture + 0x72)) : 0.0f;
    g_frame.draws.push_back(d);
    g_by_target[g_draw_target & 15].direct++;
    g_by_target[g_draw_target & 15].target = g_target;
    g_clip_new = true;
    g_gpu_drawn += b.count, g_gpu_draws++;
    return true;
}

// ---- a car's parts that turn on the car: the wheels (the parked Hz trial of 2026-12-02, brought in 2026-12-10) ---------------------------------------
// All a car draws goes with the car as one body (mid_matrix), and a wheel's own turn was the frame's in every picture between:
// the wheel stood at the frame's angle while the car came on from the frame before (the user, 2026-12-02, of the pictures between:
// fix the parts that have no frame before). Now a draw of a car's is also looked for a frame back, by the car, its strip and its
// place (the nearest within 25 cm of where the car's move alone would have it): what the car's move does not explain of its
// matrix then is a turn in its own space (D below), and a picture at f turns it back by (1 - f) of that (native_vk.cpp,
// picture_clip). A turn seen a frame apart is known only up to whole turns, and at 230 km/h and more a wheel turns more than half
// a turn a frame: the angle is taken nearest the one of the frame before (the wheel speeds up slowly), else nearest what the
// car's way over the wheel's radius gives (the radius learnt from frames where the angle is clear). HP2_WHEELSPIN=0: as before.
struct SpinSeen {
    float w[16];                            // the part's local-world matrix this frame
    bool turning;                           // it turned on the car since the frame before: what follows is known
    float axis[3], angle, c[3], par[3];
    int how;                                // (stage A build 2) spin_solve's answer: 0 no turn, 1 the turn above, 2 a turn it cannot make out
};
static std::unordered_map<u64, std::vector<SpinSeen>> g_spin_now, g_spin_prev;     // by the Car and the strip
static std::unordered_map<u32, float> g_wheel_r;    // by the Car: its wheels' radius as learnt, metres
static u64 g_mid_spun;
static const bool g_spin_on = !(getenv("HP2_WHEELSPIN") && atoi(getenv("HP2_WHEELSPIN")) == 0);
static void spin_put(NativeDraw &d, const SpinSeen &s)
{
    d.spin = true;
    memcpy(d.spin_axis, s.axis, sizeof d.spin_axis);
    d.spin_angle = s.angle;
    memcpy(d.spin_c, s.c, sizeof d.spin_c);
    memcpy(d.spin_par, s.par, sizeof d.spin_par);
    g_mid_spun++;
}
// mid_spin's sums for a part whose matrix this frame is s.w (2026-12-15, stage A build 2: shared with the card's car jobs,
// car_part_spin): the part a frame back among `prev` by the car's move (move, step: the car's), its turn in its own space beyond
// that move. s.how 0: no turn (not seen a frame back, or still on the car), 1: s.turning and the turn, 2: it turned by what is no
// turn alone, or by half a turn exactly (the stream's draw then had no turn back either). learn: the wheel's radius learnt from it
static void spin_solve(SpinSeen &s, const std::vector<SpinSeen> *prev, const float move[16], float step, u32 pcar, bool learn)
{
    s.turning = false;
    s.how = 0;
    if (!prev) return;
    float pred[16];                         // where the car's move alone puts the part a frame back
    mul(pred, move, s.w);
    const SpinSeen *was = nullptr;
    float least = 0.0625f;
    for (const SpinSeen &p : *prev) {
        const float fx = p.w[12] - pred[12], fy = p.w[13] - pred[13], fz = p.w[14] - pred[14], far = fx * fx + fy * fy + fz * fz;
        if (far < least) least = far, was = &p;
    }
    if (!was) return;
    float back[16], D[16];
    if (!invert4(pred, back)) {
        s.how = 2;
        return;
    }
    mul(D, back, was->w);                   // the part's own space now to its own space a frame before, beyond the car's move
    for (int c = 0; c < 3; c++) {           // a turn, nothing else: the columns of unit length
        const float l = D[c * 4] * D[c * 4] + D[c * 4 + 1] * D[c * 4 + 1] + D[c * 4 + 2] * D[c * 4 + 2];
        if (!(l > 0.96f && l < 1.04f)) {
            s.how = 2;
            return;
        }
    }
    // R[r][c] = D[c * 4 + r]: the angle and the axis of the turn
    const float cs = 0.5f * (D[0] + D[5] + D[10] - 1.0f);
    float ax[3] = {D[6] - D[9], D[8] - D[2], D[1] - D[4]};
    const float sn2 = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    float th = atan2f(0.5f * sn2, cs);
    if (!(th > 0.005f)) return;             // still on the car (a body's part)
    if (sn2 < 0.04f) {                      // half a turn exactly: as before
        s.how = 2;
        return;
    }
    for (float &a : ax) a /= sn2;
    if (was->turning && ax[0] * was->axis[0] + ax[1] * was->axis[1] + ax[2] * was->axis[2] < 0) {
        for (float &a : ax) a = -a;
        th = -th;
    }
    const float turn = 6.2831853f;
    const float cand[3] = {th, th - turn, th + turn};
    int pick = 0;
    float &r = g_wheel_r[pcar];
    if (was->turning) {
        for (int i = 1; i < 3; i++)
            if (fabsf(cand[i] - was->angle) < fabsf(cand[pick] - was->angle)) pick = i;
    } else if (r > 0 && step > 0) {
        const float want = step / r;
        for (int i = 1; i < 3; i++)
            if (fabsf(fabsf(cand[i]) - want) < fabsf(fabsf(cand[pick]) - want)) pick = i;
    }
    const float angle = cand[pick];
    if (learn && fabsf(angle) > 0.26f && fabsf(angle) < 2.6f && step > 0.02f) {
        const float seen = step / fabsf(angle);
        if (seen > 0.15f && seen < 0.8f) r = r > 0 ? 0.9f * r + 0.1f * seen : seen;
    }
    // the turn's line: the slide along it, and the point it goes through (a turn about c: t = c - R c)
    const float t[3] = {D[12], D[13], D[14]};
    const float along = t[0] * ax[0] + t[1] * ax[1] + t[2] * ax[2];
    const float q[3] = {t[0] - along * ax[0], t[1] - along * ax[1], t[2] - along * ax[2]};
    const float cot = cosf(0.5f * th) / sinf(0.5f * th);
    const float cr[3] = {ax[1] * q[2] - ax[2] * q[1], ax[2] * q[0] - ax[0] * q[2], ax[0] * q[1] - ax[1] * q[0]};
    s.turning = true;
    s.how = 1;
    memcpy(s.axis, ax, sizeof s.axis);
    s.angle = angle;
    for (int i = 0; i < 3; i++) s.c[i] = 0.5f * (q[i] + cot * cr[i]), s.par[i] = along * ax[i];
}
static void mid_spin(NativeDraw &d, u32 strip)
{
    if (!g_spin_on || !g_owner || !g_owner->moves || !g_owner->pcar) return;
    const u64 key = (u64)g_owner->pcar << 32 | strip;
    std::vector<SpinSeen> &mine = g_spin_now[key];
    for (const SpinSeen &s : mine)
        if (!memcmp(s.w, g_now_l, sizeof s.w)) {   // the same part in another view this frame
            if (s.turning) spin_put(d, s);
            return;
        }
    mine.emplace_back();
    SpinSeen &s = mine.back();
    memcpy(s.w, g_now_l, sizeof s.w);
    const auto was_it = g_spin_prev.find(key);
    spin_solve(s, was_it == g_spin_prev.end() ? nullptr : &was_it->second, g_owner->move, g_owner->step, g_owner->pcar, true);
    if (s.turning) spin_put(d, s);
}

// ---- stage A build 2 (2026-12-15): a car's part that turns on the car, by the card ------------------------------------------------
// With pictures between frames a wheel (its spin, its steering) was the stream's, whose draw turns it back by its own turn
// (NativeDraw::spin); the card's object would go halfway by its two matrices' mean, a flattened wheel. Now the card draws it too: its
// matrices this frame and the frame before by the Car and the model (as the stream's by the strip), the turn by mid_spin's sums
// (spin_solve), and the renderer makes each picture's matrix of the job's two as picture_clip makes the stream's (native_vk.cpp,
// job_spin_clip): the same numbers, the same sums. 0: no turn to make (the card's two matrices are the stream's), 1: a turn, in out,
// 2: the stream's (HP2_CARSPIN=0, or the cars' jobs with the camera apart, HP2_CARCLIPS=0: every part that turns, as before)
static bool carclips_on();
static std::unordered_map<u64, std::vector<SpinSeen>> g_cpart_now, g_cpart_prev;     // by the Car and the model (swapped as g_spin_*)
static bool carspin_on()
{
    static const bool on = [] {
        const char *e = getenv("HP2_CARSPIN");
        const bool v = !(e && atoi(e) == 0) && carclips_on();
        fprintf(g_hle_log, "native: stage A build 2 (2026-12-15): a car's wheels with pictures between frames: %s\n",
                v ? "the card's, each picture's turn back made as the stream's (HP2_CARSPIN=0 off)"
                  : !(e && atoi(e) == 0) ? "the stream's, as before (the cars' jobs with the camera apart, HP2_CARCLIPS=0)" : "the stream's, as before (HP2_CARSPIN=0)");
        return v;
    }();
    return on;
}
static int car_part_spin(u32 solid, const float L[16], NativeSpin &out)
{
    const bool on = carspin_on();
    if (!g_car_call.pcar) return on ? 0 : 2;
    const u64 key = (u64)g_car_call.pcar << 32 | solid;
    std::vector<SpinSeen> &mine = g_cpart_now[key];
    SpinSeen fresh;
    const SpinSeen *seen = nullptr;
    for (const SpinSeen &q : mine)
        if (!memcmp(q.w, L, sizeof q.w)) {  // the same part in another view this frame
            seen = &q;
            break;
        }
    if (!seen) {
        memcpy(fresh.w, L, sizeof fresh.w);
        const auto was_it = g_cpart_prev.find(key);
        spin_solve(fresh, was_it == g_cpart_prev.end() ? nullptr : &was_it->second, g_car_call.move, g_car_call.step, g_car_call.pcar, on);
        if (mine.size() < 64) mine.push_back(fresh);
        seen = &fresh;
    }
    if (!on) return seen->how ? 2 : 0;      // (as before: a part that turns, the stream's)
    if (seen->how == 1 && g_spin_on) {
        memcpy(out.axis, seen->axis, sizeof out.axis);
        out.angle = seen->angle;
        memcpy(out.c, seen->c, sizeof out.c);
        memcpy(out.par, seen->par, sizeof out.par);
        return 1;
    }
    if (seen->how) g_frame.obj_stats.car_spin_plain++;
    return 0;
}

// d's clip_mid, for a draw of strips that starts with the strip at `strip`. g_clip and g_now_* are the draw's.
// A car's draw goes with the car. Any other is taken to stand where it stands (the scenery: the camera alone moves), and is noted
// for mid_resolve, which looks at the whole frame once it is all there.
static void mid_matrix(NativeDraw &d, u32 strip)
{
    g_mid_draws++;
    const PackSeen *pack = pack_seen(g_pack);
    const bool view = pack && pack->has_prev;
    const float *before = g_now_l;
    float moved[16];
    if (g_owner) {
        // a car's: as one body with the car
        if (g_owner->moves) mul(moved, g_owner->move, g_now_l), before = moved;
        g_mid_owned++;
        if (g_mid_auditing) mid_audit(g_texture, g_draw_target, !view ? MA_CUT : g_owner->moves ? MA_CAR : MA_CAR_NEW, g_node_poly);
    } else {
        g_mid_now.emplace_back();
        MidKey &key = g_mid_now.back();
        key.strip = strip;
        key.target = (u8)g_draw_target;
        key.taken = 0;
        key.poly = g_node_poly;
        key.draw = (u32)g_frame.draws.size();
        key.texture = g_texture;
        key.pack = view ? pack : nullptr;
        key.half_w = LW(g_target + 0x1c) / 2;
        key.half_h = LW(g_target + 0x20) / 2;
        key.z_scale = depth_scale(g_target);
        memcpy(key.local, g_now_l, sizeof key.local);
    }
    if (!view) return;
    float prev[16];
    clip_matrix_host(prev, pack->prev_p, pack->prev_q, before, LW(g_target + 0x1c) / 2, LW(g_target + 0x20) / 2, depth_scale(g_target));
    for (int i = 0; i < 16; i++) d.clip_mid[i] = 0.5f * (prev[i] + d.clip[i]);
    d.has_mid = true;
    g_mid_made++;
    if (g_owner) mid_spin(d, strip);        // a wheel: its own turn too
}

static inline float mid_far2(const float *a, const float *b)
{
    const float dx = a[12] - b[12], dy = a[13] - b[13], dz = a[14] - b[14];
    return dx * dx + dy * dy + dz * dz;
}
// the most an axis turned between two matrices, in degrees
static float mid_turn(const float *a, const float *b)
{
    float least = 1;
    for (int c = 0; c < 3; c++) {
        const float *x = a + c * 4, *y = b + c * 4;
        const float lx = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]), ly = sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
        if (lx < 1e-12f || ly < 1e-12f) continue;
        least = std::min(least, (x[0] * y[0] + x[1] * y[1] + x[2] * y[2]) / (lx * ly));
    }
    return acosf(std::max(-1.0f, std::min(1.0f, least))) * 57.29578f;
}

// The frame's lists are all read: which of the world's draws moved since the frame before, and from where (the third version,
// 2026-11-14; the user: "some objects of the track still jerk").
// The second version looked for each draw's strip in the frame before as the draw came, first in the lists' order and then the
// nearest of the kind, and took what it found within 8 m for the same thing a frame earlier. Scenery is full of the same model many
// times over a few metres apart (posts, fence spans, barriers, trees): whenever one of them came into sight or left it, the
// others were matched each with its NEIGHBOUR and drawn halfway to it for a picture. Passing a fence did that all the time.
// Now nothing is taken for a move that can be anything else:
//  - a draw whose strip was drawn the frame before with the very same matrix stands still, and that draw of the frame before
//    is then nobody else's past;
//  - one drawn at the very same place with another matrix turned where it stands (the trees of the desert sway in the wind,
//    hundreds of one model): from that one;
//  - of what is left on both sides, a draw moved from the nearest one of the frame before within 3 m, if no other draw left
//    is nearer to that one (a new post next to a post that moves is no move of the post);
//  - all else stands where it stands: new in sight, or its past is not known. For the scenery that is right whatever happens.
static u64 g_mid_resolve_ns, g_mid_resolves;
static void mid_resolve()
{
    if (!g_double_now) return;
    struct Timed {
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Timed() { g_mid_resolve_ns += (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), g_mid_resolves++; }
    } timed;
    const size_t n = g_mid_now.size();
    std::vector<u32> &on = g_mid_order_now, &op = g_mid_order_prev;
    on.resize(n);
    for (u32 i = 0; i < (u32)n; i++) on[i] = i;
    std::sort(on.begin(), on.end(), [](u32 a, u32 b) { return mid_less(g_mid_now[a], g_mid_now[b]); });
    if (op.size() != g_mid_prev.size()) g_mid_prev.clear(), op.clear();
    const size_t m = op.size();
    static std::vector<u32> left_now, left_prev;
    const auto move_from = [](const MidKey &now, const MidKey &was) {
        if (!now.pack || now.draw >= g_frame.draws.size()) return;
        NativeDraw &d = g_frame.draws[now.draw];
        float prev[16];
        clip_matrix_host(prev, now.pack->prev_p, now.pack->prev_q, was.local, now.half_w, now.half_h, now.z_scale);
        for (int k = 0; k < 16; k++) d.clip_mid[k] = 0.5f * (prev[k] + d.clip[k]);
        d.cam = 0, d.local = 0;             // (the scene's catalog: moved, so not by the camera alone)
        g_mid_matched++;
    };
    size_t i = 0, j = 0;
    while (i < n) {
        const u64 key = mid_key(g_mid_now[on[i]]);
        size_t i_end = i;
        while (i_end < n && mid_key(g_mid_now[on[i_end]]) == key) i_end++;
        while (j < m && mid_key(g_mid_prev[op[j]]) < key) j++;
        size_t j_end = j;
        while (j_end < m && mid_key(g_mid_prev[op[j_end]]) == key) j_end++;
        left_now.clear();
        left_prev.clear();
        // the same place: both runs are in the order of their places
        size_t b = j;
        for (size_t a = i; a < i_end; a++) {
            const MidKey &now = g_mid_now[on[a]];
            while (b < j_end && mid_place_cmp(g_mid_prev[op[b]], now) < 0) b++;
            bool still = false;
            MidKey *turned = nullptr;       // at the same place with another matrix: the first that is nobody's yet, else any
            for (size_t e = b; e < j_end && mid_place_cmp(g_mid_prev[op[e]], now) == 0; e++) {
                MidKey &was = g_mid_prev[op[e]];
                if (!memcmp(was.local, now.local, sizeof now.local)) still = true, was.taken = 1;
                else if (!turned || (turned->taken && !was.taken)) turned = &was;
            }
            if (still) {
                g_mid_still++;
                if (g_mid_auditing) mid_audit(now.texture, now.target, now.pack ? MA_STILL : MA_CUT, now.poly);
            } else if (turned) {
                // Turned by more than a right angle in a frame it is another thing put at the same place (a pole and its mirrored
                // twin, as one goes out of sight and the other comes in): it stands, and that one is nobody's past.
                const float turn = mid_turn(turned->local, now.local);
                turned->taken = 1;
                if (g_mid_auditing) mid_audit(now.texture, now.target, !now.pack ? MA_CUT : turn <= 90.0f ? MA_TURNED : MA_NEW, now.poly, 0, turn);
                if (turn <= 90.0f) move_from(now, *turned);
            } else {
                left_now.push_back(on[a]);
            }
        }
        for (b = j; b < j_end; b++)
            if (!g_mid_prev[op[b]].taken) left_prev.push_back(op[b]);
        // a crowd of the same thing all moving (never seen): left standing rather than a frame spent on pairing them
        const bool crowd = left_now.size() + left_prev.size() > 1024;
        if (crowd && !left_prev.empty() && !left_now.empty()) {
            if (g_mid_crowds++ < 8 && getenv("HP2_NATIVELOG")) {
                const MidKey &k = g_mid_now[left_now[0]];
                fprintf(g_hle_log, "native: 120: a crowd at frame %u: %zu draws now and %zu of the frame before with the strip at %08x on target %u (%s), unpaired\n", g_frame_no,
                        left_now.size(), left_prev.size(), k.strip, k.target, k.texture ? (const char *)host(k.texture + 8) : "-");
            }
        }
        for (u32 a : left_now) {
            const MidKey &now = g_mid_now[a];
            const MidKey *was = nullptr;
            // 3 m a frame is 650 km/h: nothing of the game's moves so fast (a car at its best, a sign it knocked off: 1.4 m). Further
            // off it is another one of the kind: a span of a fence leaving the picture as the next but one comes into it (the
            // spans are 5 to 8 m apart; at 8 m here some 700 draws of a 100 s race were taken for moves that way).
            float least = 9.0f;
            if (!crowd)
                for (u32 q : left_prev) {
                    const float far = mid_far2(g_mid_prev[q].local, now.local);
                    if (far < least) least = far, was = &g_mid_prev[q];
                }
            if (was)
                for (u32 other : left_now)
                    if (other != a && mid_far2(g_mid_now[other].local, was->local) < least) {
                        was = nullptr;
                        break;
                    }
            if (g_mid_auditing)
                mid_audit(now.texture, now.target, !now.pack ? MA_CUT : was ? MA_MOVED : MA_NEW, now.poly, was ? sqrtf(least) : 0, was ? mid_turn(was->local, now.local) : 0);
            if (was) move_from(now, *was);
        }
        i = i_end;
        j = j_end;
    }
}

// a frame begins: whether it is one to draw twice, and the last frame's draws to match this one's with
static void mid_frame()
{
    static const bool off = getenv("HP2_NO120") != nullptr;
    // In the menus too since 2026-12-10 (the user's 144 Hz screen, his "menus smooth too"): they were the game's 60 frames, each
    // shown for 2 or 3 of the screen's refreshes in turn at 144, and their slides and the turning car went by jerks. The menus are
    // the game's Flailer objects as the HUD is (hud_between) and the car on show is a car's draws (mid_matrix).
    g_double_now = !off && pc_picture_rate() > 60;
    g_mid_prev.swap(g_mid_now);
    g_mid_now.clear();
    g_mid_order_prev.swap(g_mid_order_now);
    g_mid_order_now.clear();
    g_poses_prev.swap(g_poses_now);
    g_poses_now.clear();
    g_spin_prev.swap(g_spin_now);
    g_spin_now.clear();
    g_cpart_prev.swap(g_cpart_now);          // (stage A build 2: the cars' parts on the card)
    g_cpart_now.clear();
    g_car_moves.clear();
    g_rvm_was = g_rvm_now;
    g_rvm_now = false;
    g_pcar_was = g_pcar_now;
    g_pcar_now = false;
    shadow_frame();
    g_parts_prev.swap(g_parts_now);
    g_parts_now.clear();
    std::sort(g_parts_prev.begin(), g_parts_prev.end(), [](const MidParticle &a, const MidParticle &b) { return a.at < b.at; });
    g_parts_systems_n = 0;
    g_particle_ranges.clear();
    port_sprites_frame();
    g_owners.clear();
    g_owner = g_strip_owner = g_owner_last = nullptr;
    if (g_double_now && g_frame_no % 600 == 0 && getenv("HP2_NATIVELOG"))
        fprintf(g_hle_log, "native: 120: %llu draws of strips so far, %llu with a halfway matrix, %llu a car's, %llu at the place of the frame before, %llu moved, "
                           "%llu cuts, %llu crowds; %llu draws of packets moved; %zu cars the last frame; the pairing took %.3f ms a frame; "
                           "%llu sprites of particles: %llu from their place a frame before, %llu born since, %llu with no particle found\n",
                (unsigned long long)g_mid_draws, (unsigned long long)g_mid_made, (unsigned long long)g_mid_owned, (unsigned long long)g_mid_still,
                (unsigned long long)g_mid_matched, (unsigned long long)g_mid_cuts, (unsigned long long)g_mid_crowds, (unsigned long long)g_mid_direct,
                g_poses_prev.size(), g_mid_resolves ? (double)g_mid_resolve_ns / (double)g_mid_resolves * 1e-6 : 0.0, (unsigned long long)g_mid_sprites,
                (unsigned long long)g_mid_sprites_tracked, (unsigned long long)g_mid_sprites_born, (unsigned long long)g_mid_sprites_lost);
    if (g_mid_auditing && g_double_now && g_frame_no % 1800 == 0) mid_audit_write();
    if (g_frame_no % 1800 == 0) still60_write();
}

// The list's strips looked up ahead, by the workers (cores.h). A strip seen before is found by its address in a table of 16 MB, a line
// of the CPU's cache a strip, and a heavy frame has 65 thousand strips: the waits for memory were most of the reading. They are
// all independent, and the lookup writes nothing (the game's thread stands meanwhile, so nothing writes the game's memory either):
// the workers do it for the whole list at once, and the reading, still one strip after another in the list's order, takes each
// answer from g_ahead. A list of fewer than 2048 strips is not worth waking them.
// OFF unless HP2_LOOKAHEAD=1. Measured 2026-11-14 (demo 4, the user's settings, two pairs of runs one after another): the lists cost
// 1.37 and 1.18 ms a frame with it, 1.14 and 1.06 without, and the game's thread 75 to 77 bn cycles against 73. The waits for memory
// were already overlapped by the reading's own prefetch (four nodes ahead), so what the workers save is less than waking them and
// walking the list twice cost. Checked to give the same strips (HP2_AHEADCHECK=1: 10 million, none differ); kept for a slower
// processor to be measured on.
static std::vector<StripAhead> g_ahead;
static u32 g_ahead_at;                      // the next strip's place in it, as the list is read
static bool g_ahead_on;
static u64 g_ahead_lists, g_ahead_strips, g_ahead_known;
static void look_ahead(u32 list)
{
    static const bool off = getenv("HP2_LOOKAHEAD") == nullptr;
    g_ahead_on = false;
    if (off || !cores_workers() || !g_cache_cap || g_cache_off || g_cache_checking) return;
    struct Packet {
        u32 data, qwords;
    };
    static std::vector<Packet> strips;
    strips.clear();
    for (u32 node = LW(list); node; node = LW(node)) {
        const u32 type = LH(node + 4);
        if (type != EDMA_STRIP && type != EDMA_POLY3D) continue;
        const u32 count = LH(node + 8);
        for (u32 i = 0; i < count; i++) strips.push_back({LW(node + 12 + i * 8), LH(node + 10 + i * 8)});
    }
    const size_t n = strips.size();
    if (n < 2048) return;
    if (g_ahead.size() < n) g_ahead.resize(n);
    if (g_strip_seen.empty()) strip_seen(0);        // the table made here, not by two workers at once
    const u32 generation = g_strip_generation;
    const size_t piece = 1024;
    jobs_each((int)((n + piece - 1) / piece), [&](int at, int) {
        const size_t from = (size_t)at * piece, to = std::min(n, from + piece);
        for (size_t i = from; i < to; i++) {
            if (i + 8 < to) __builtin_prefetch(strip_seen(strips[i + 8].data));
            const u32 data = strips[i].data, qwords = strips[i].qwords;
            const StripSeen *seen = strip_seen(data);
            StripAhead &a = g_ahead[i];
            a.known = seen->fast && seen->data == data && seen->qwords == qwords && seen->generation == generation &&
                      seen->stamp == memwatch_stamp(data, qwords * 16);
            if (a.known) a.strip = seen->strip;
        }
    });
    g_ahead_at = 0;
    g_ahead_on = true;
    g_ahead_lists++;
    g_ahead_strips += n;
    if (g_native_stats)
        for (size_t i = 0; i < n; i++) g_ahead_known += g_ahead[i].known;
}

// (stage 8) the cars' jobs: whose call each was (CarCall::from: the car's MidOwner once its call is over, mid_owner_of), 0 the world's
static std::vector<u32> g_car_job_from;
static inline u32 car_job_from(u32 j) { return j < g_car_job_from.size() ? g_car_job_from[j] : 0u; }
static std::vector<NativeRange> g_obj_piece_rng;    // (stage 8) a car model's registry records' indices in the cache (its casters')
static void obj_car_casters(const NativeObjBin &bin, u32 draw_at);
static bool objcars_on()
{
    static const bool on = !(getenv("HP2_OBJCARS") && atoi(getenv("HP2_OBJCARS")) == 0);
    return on;
}
// (stage 8, 2026-12-12 02:00, the user: the scuffs flicker in Photo mode) a car's jobs drawn with the stream's own matrices (obj_marker)
static bool carclips_on()
{
    static const bool on = !(getenv("HP2_CARCLIPS") && atoi(getenv("HP2_CARCLIPS")) == 0);
    static bool told;
    if (!told) {
        told = true;
        fprintf(g_hle_log, "native: stage 8, the cars' jobs with the stream's own matrices (2026-12-12): %s\n",
                on ? "on (HP2_CARCLIPS=0 off)" : "off, the camera apart (HP2_CARCLIPS=0)");
    }
    return on;
}

// ---- the world's objects by the card: a bin's node read (native.h, NativeObjStrip; the rest by stuff_scenery_native) -------------
// The node stands in the texture's list of the view where the strips' nodes stood, so the draw it makes stands among the frame's draws
// where theirs did. The draw's state is the texture's in the view, as strip_state gives a strip's draw there; the camera is the view's
// (frame_cam, from the list's pack as clip_read reads it); the jobs' lights are made now, as the strips' were when their nodes were
// read (the light context and the material, read now: update_light's pair, once a pair a frame).
static std::unordered_map<u64, int> g_obj_light_of;     // (context, material's quads) -> the frame's light; emptied each frame
static u64 g_obj_bins_read, g_obj_bins_no_cam;
static int obj_light(u32 ctx, u32 quads)
{
    const u64 key = (u64)ctx << 32 | quads;
    const auto it = g_obj_light_of.find(key);
    if (it != g_obj_light_of.end()) return it->second;
    NativeLight l;
    memcpy(l.q[0], host(ctx), 18 * 16);
    memcpy(l.q[18], host(quads), 4 * 16);
    g_frame.lights.push_back(l);
    const int at = (int)g_frame.lights.size() - 1;
    g_obj_light_of.emplace(key, at);
    return at;
}
static void obj_marker(u32 b)
{
    NativeObjBin &bin = g_frame.obj_bins[b];
    if (bin.draw || !bin.jobs) return;      // (a node read twice: one draw)
    g_obj_bins_read++;
    // the view's pack, as clip_read reads it (the local-world matrix is each object's own)
    if (g_pack_stale || !g_state_keep) {
        g_pack_stale = false;
        g_pack_slot = -1;
        read_quads(g_pack, g_now_p, 4);
        read_quads(g_pack + 64, g_now_q, 2);
    }
    const uint16_t cam = frame_cam();
    if (!cam) {                             // (no camera for it: not drawn; the game's thread counts it)
        g_obj_bins_no_cam++;
        g_frame.obj_stats.no_cam++;
        return;
    }
    // the jobs' lights: the pair each strip's draw had (update_light), none where the strips are not lit
    const u32 quads = LW(g_pc_ctx->r[28].w[0] - 21424) ? 256 : 192;     // (EDMA_LIGHTMATERIAL's: the race's or the frontend's)
    int first_light = -1;
    u32 min_a = 255;
    for (u32 j = bin.first; j != UINT32_MAX; j = g_frame.obj_jobs[j].next) {
        NativeObjJob &job = g_frame.obj_jobs[j];
        min_a = std::min(min_a, job.min_a);
        job.light = (job.flags & 0x1c0) && job.ctx && job.mat ? obj_light(job.ctx, job.mat + quads) : -1;
        if (first_light < 0) first_light = job.light;
    }
    // the bin's kind: its passes (the road's, the sphere map, gloss), and (stage B) a seam's strips, which keep them (native_vk.cpp)
    const u32 flags = g_frame.obj_jobs[bin.first].flags & (0x144u | kSeamFlag);
    g_strip_flags = flags & 0x144u;
    g_light = first_light;
    NativeDraw d;
    memcpy(d.clip, g_frame.cams[cam - 1].v, sizeof d.clip);
    memset(d.clip_mid, 0, sizeof d.clip_mid);
    d.has_mid = false;
    d.first = 0;
    d.count = bin.strips;
    d.indexed = true;                       // (no geometry of its own: nothing takes it for the frame's own vertices)
    d.ranges = 0;
    d.vmin_a = (u8)min_a;                   // (its strips' least: native_frame_clips's atest_never as for theirs)
    strip_state(d);
    d.flags = flags | debug_flags();
    d.light = first_light;
    d.snap_x = (float)(LW(g_target_ptr + 0x1c) / 2);
    d.snap_y = (float)(LW(g_target_ptr + 0x20) / 2);
    d.cam = cam;
    d.local = 0;
    d.obj = b + 1;
    // (stage 8) a bin of cars' parts: its draw is a car's (Ambient Occlusion's world goes before it), its jobs cast the cars' shadows
    bool car = false;
    for (u32 j = bin.first; j != UINT32_MAX && !car; j = g_frame.obj_jobs[j].next) car = car_job_from(j) != 0;
    d.car = car;
    // (stage 8, 2026-12-12 02:00) A car's job is drawn with the matrices the stream makes for the car's own draws: clip_now's (the
    // view's pack, the job's local-world matrix, the target's half size and depth scale) and, with pictures between frames, mid_matrix's
    // halfway one (the pack of the frame before, the matrix moved with the car). The same function on the same numbers: the same
    // matrices to the bit, so what the stream draws over the body (the scuffs, the glass, a part the registry has not) has the body's
    // very depth. The camera apart (native.vert's camera_times) is the same sums in another order: their depths differed in the last
    // bits and a layer over the body flickered (the user, Photo mode). HP2_CARCLIPS=0: the camera apart, as before.
    if (car && carclips_on()) {
        const int hw = (int)(LW(g_target + 0x1c) / 2), hh = (int)(LW(g_target + 0x20) / 2);
        const float zs = depth_scale(g_target);
        const PackSeen *pack = g_double_now ? pack_seen(g_pack) : nullptr;
        const bool view = pack && pack->has_prev;
        for (u32 j = bin.first; j != UINT32_MAX; j = g_frame.obj_jobs[j].next) {
            const u32 from = car_job_from(j);
            NativeObjJob &job = g_frame.obj_jobs[j];
            if (!from || !job.local || job.local > g_frame.locals.size()) continue;
            float L[16];
            NativeMat now;
            memcpy(L, g_frame.locals[job.local - 1].m, sizeof L);
            clip_matrix_host(now.m, g_now_p, g_now_q, L, hw, hh, zs);
            g_frame.locals.push_back(now);
            job.clip_at = (u32)g_frame.locals.size();
            job.clip_mid_at = 0;
            if (view) {
                const MidOwner *o = mid_owner_of(from);
                float moved[16], prev[16];
                const float *before = L;
                if (o && o->moves) mul(moved, o->move, L), before = moved;
                clip_matrix_host(prev, pack->prev_p, pack->prev_q, before, hw, hh, zs);
                NativeMat half;
                for (int i = 0; i < 16; i++) half.m[i] = 0.5f * (prev[i] + now.m[i]);
                g_frame.locals.push_back(half);
                job.clip_mid_at = (u32)g_frame.locals.size();
            }
            g_frame.obj_stats.car_baked++;
        }
    }
    if (g_draw_target == 7) g_rvm_now = true;
    g_frame.draws.push_back(d);
    bin.draw = (u32)g_frame.draws.size();
    if (car) obj_car_casters(bin, bin.draw - 1);
    g_clip_new = true;                      // the next strip's draw is one of its own
    g_light = -1;                           // (update_light makes the next strip's again)
}

void native_read_list(u32 list)
{
    g_stat.lists++;
    g_list_serial++;                        // a draw's state and the view's pack are kept within a list only (strip_state, clip_read)
    g_pack_stale = true;
    look_ahead(list);
    // A strip is known by its address from a table of 16 MB (strip_seen), a line of the CPU's cache a strip, and a heavy frame asks for
    // 65 thousand of them all over it: each was a wait for memory. So the line of the strip four nodes on is asked for now, and the
    // wait is over by the strip's turn. (RenderStrips makes a node a strip.)
    const bool by_address = g_cache_cap && !g_cache_off && !g_ahead_on;
    u32 ahead = LW(list);
    const auto ask = [&] {
        if (!ahead || !by_address) return;
        const u32 t = LH(ahead + 4);
        if (t == EDMA_STRIP || t == EDMA_POLY3D) {
            __builtin_prefetch(strip_seen(LW(ahead + 12)));
        } else if (t == EDMA_RUN) {         // a run's record, wherever it is among the frame's
            const u32 at = LW(ahead + 12);
            if (at < g_runs.size()) __builtin_prefetch(&g_runs[at]);
        }
    };
    ask();
    for (int i = 0; i < 3 && ahead; i++) ahead = LW(ahead), ask();
    const bool owners = !g_owners.empty();
    g_owner = nullptr;
    for (u32 node = LW(list); node; node = LW(node)) {
        if (ahead) ahead = LW(ahead), ask();
        u32 type = LH(node + 4), data = LW(node + 12);
        // the next node's run: its record was asked for three nodes ago, now its strips and its ranges
        if (by_address)
            if (const u32 next = LW(node))
                if (LH(next + 4) == EDMA_RUN) {
                    const u32 at = LW(next + 12);
                    if (at < g_runs.size()) {
                        const DirectRun &r = g_runs[at];
                        if (r.strip0 < g_run_strips.size()) __builtin_prefetch(&g_run_strips[r.strip0]);
                        if (r.range0 < g_run_ranges.size()) __builtin_prefetch(&g_run_ranges[r.range0]);
                    }
                }
        if (owners) g_owner = mid_owner_of(node);
        if (g_native_stats) g_nodes_seen[type & 15]++;
        switch (type) {
        case EDMA_SETTARGET:
            g_target = data;
            g_target_ptr = data;
            g_mode = LH(node + 6);
            g_pack_stale = true;
            if (dumping())                          // the target's GS registers, as the game sends them
                if (u32 block = LW(data + 0x7c + (g_mode & 3) * 4)) {
                    fprintf(g_hle_log, "dump target %u mode %u regs", LW(data), g_mode);
                    for (u32 q = 1; q < 14; q++) fprintf(g_hle_log, " %02x=%08x%08x", LB(block + q * 16 + 8), LW(block + q * 16 + 4), LW(block + q * 16));
                    fputc(10, g_hle_log);
                }
            update_clip();
            g_clip_new = true;
            break;
        case EDMA_SET_MATRIX_PACK:
            g_pack = data;
            g_pack_stale = true;
            update_clip();
            break;
        case EDMA_SET_LOCAL_WORLD:
            g_local = data;
            update_clip();
            break;
        case EDMA_LIGHTCONTEXT:
            g_light_ctx = data;
            break;
        case EDMA_LIGHTMATERIAL:
            // eLightMaterial: the frontend's data at +192, the race's at +256 by InGameFlag
            g_light_mat = data ? data + (LW(g_pc_ctx->r[28].w[0] - 21424) ? 256 : 192) : 0;
            break;
        case EDMA_DIRECT:
            {   // TEMP HP2_FXLOG: the packets as the lists have them
                static const bool on = getenv("HP2_FXLOG") != nullptr;
                if (on && g_frame_no % 120 == 0)
                    fprintf(g_hle_log, "fxlog: frame %u list %08x packet for target %u (%s) tex %s, %u qwords, data %08x%s%c", g_frame_no, list, g_target ? LW(g_target) : 99,
                            g_target ? pc_str(LW(g_target + 4)).c_str() : "-", g_texture ? (const char *)host(g_texture + 8) : "-", LH(node + 10), data,
                            mid_particle_data(data) ? " (particles)" : "", 10);
            }
            if (main_target()) {
                g_draw_target = LW(g_target);
                if (!port_sprites_emit(data)) add_direct(data, LH(node + 10));
            }
            break;
        case EDMA_OBJECTS:                  // the world's objects by the card: a bin (obj_marker)
            if (data < g_frame.obj_bins.size() && LH(node + 10) == (u16)g_frame_no && main_target() && g_pack) {
                g_draw_target = LW(g_target);
                obj_marker(data);
            }
            break;
        case EDMA_RUN: {                    // strips handed out as a run (the direct output)
            if (g_native_stats && g_target && LW(g_target) < 16) {
                auto &t = g_by_target[LW(g_target)];
                t.strips += LH(node + 8);
                t.pack = g_pack;
                t.target = g_target;
            }
            if (data >= g_runs.size() || LH(node + 10) != (u16)g_frame_no) {      // not this frame's: nothing of it is left
                if (g_direct_stale++ < 5) fprintf(g_hle_log, "native: a run's node of another frame in list %08x (frame %u), not drawn\n", list, g_frame_no);
                break;
            }
            if (main_target() && g_pack && g_local) {
                g_draw_target = LW(g_target);
                g_node_poly = false;
                add_run(g_runs[data], LH(node + 6));
            }
            break;
        }
        case EDMA_POLY3D:                   // the same packet as a strip's: ePoly::Render3D, eEndStrip
        case EDMA_STRIP: {
            // this node's strips in g_ahead: counted for every node of the kind, drawn or not, as look_ahead counted them
            const u32 ahead_at = g_ahead_at;
            if (g_ahead_on) g_ahead_at += LH(node + 8);
            if (g_native_stats && g_target && LW(g_target) < 16) {      // HP2_NATIVESTATS's numbers
                auto &t = g_by_target[LW(g_target)];
                t.strips += LH(node + 8);
                t.pack = g_pack;
                t.target = g_target;
            }
            if (type == EDMA_POLY3D && dumping()) {
                float m[16], pq[24];
                read_quads(g_local, m, 4);
                read_quads(g_pack, pq, 6);
                fprintf(g_hle_log, "dump POLY3D target %u mode %u tex %s n %u param %x\n local", LW(g_target), g_mode, g_texture ? (const char *)host(g_texture + 8) : "-", LH(node + 8), LH(node + 6));
                for (float f : m) fprintf(g_hle_log, " %g", f);
                fprintf(g_hle_log, "\n pack");
                for (float f : pq) fprintf(g_hle_log, " %g", f);
                fprintf(g_hle_log, "\n");
                u32 d0 = LW(node + 12);
                for (u32 i = 0; i < LH(node + 10) * 4 && i < 40; i++) fprintf(g_hle_log, " %08x", LW(d0 + i * 4));
                fprintf(g_hle_log, "\n");
            }
            if (main_target() && g_pack && g_local) {
                if (type == EDMA_POLY3D && shadow_poly(node)) break;       // Shadows: High: one of a car's two, drawn the port's way
                g_debug_tint = g_shadow_debug && type == EDMA_POLY3D && g_texture && shadow_texture(g_texture);
                g_draw_target = LW(g_target);
                u32 count = LH(node + 8);
                g_node_poly = type == EDMA_POLY3D;
                // The packets are all over the game's memory, and a heavy frame reads some 40 MB of them: the next strip's first lines and
                // the next node are asked for while this strip is worked on, so the memory's wait runs beside the work, not before it
                if (const u32 next = LW(node))
                    if (const u8 *p = host(next)) __builtin_prefetch(p);
                for (u32 i = 0; i < count; i++) {
                    if (i + 1 < count)
                        if (const u8 *p = host(LW(node + 12 + (i + 1) * 8))) {
                            __builtin_prefetch(p);
                            __builtin_prefetch(p + 64);
                            __builtin_prefetch(p + 128);
                            __builtin_prefetch(p + 192);
                        }
                    add_strip(LW(node + 12 + i * 8), LH(node + 10 + i * 8), LH(node + 6), g_ahead_on ? &g_ahead[ahead_at + i] : nullptr);
                }
                g_debug_tint = false;
            }
            break;
        }
        }
    }
    g_ahead_on = false;
}

// HP2_NATIVELOG: what the frame had and the numbers step 1 rests on
static void log_frame()
{
    static int frames;
    static const bool on = getenv("HP2_NATIVESTATS") != nullptr;    // the lists' numbers every 120 frames: their writes cost a frame
    if (!on || ++frames % 120) return;
    fprintf(g_hle_log, "native: light garbage cleared so far: %u\n", g_light_garbage);
    fprintf(g_hle_log, "native: frame %d lists %llu strips %llu bad %llu verts %llu tris %llu draws %zu\n", frames,
            (unsigned long long)g_stat.lists, (unsigned long long)g_stat.strips, (unsigned long long)g_stat.bad,
            (unsigned long long)g_stat.verts, (unsigned long long)g_stat.tris, g_frame.draws.size());
    for (auto &t : g_by_target) {
        if (!t.target) continue;
        fprintf(g_hle_log, "native: target %u %s scissor %d %d %d %d strips %llu direct %llu +44 %x +74 %g\n", LW(t.target), pc_str(LW(t.target + 4)).c_str(),
                LW(t.target + 0x14), LW(t.target + 0x18), LW(t.target + 0x1c), LW(t.target + 0x20), (unsigned long long)t.strips,
                (unsigned long long)t.direct, LW(t.target + 0x44), *(float *)host(t.target + 0x74));
        for (u32 m = 0; m < 4; m++) {
            u32 block = LW(t.target + 0x7c + m * 4);
            if (!block) continue;
            fprintf(g_hle_log, "native:   mode %u regs", m);
            for (u32 q = 1; q < 14; q++)
                if (LB(block + q * 16 + 8) == 0x47 || LB(block + q * 16 + 8) == 0x4e || LB(block + q * 16 + 8) == 0x4f)
                    fprintf(g_hle_log, " %02x=%x", LB(block + q * 16 + 8), LW(block + q * 16));
            fprintf(g_hle_log, "\n");
        }
        float q[32];
        if (t.pack) read_quads(t.pack, q, 8);
        for (int i = 0; t.pack && i < 8; i++)
            fprintf(g_hle_log, "native:   pack[%d] %g %g %g %g\n", i, q[i * 4], q[i * 4 + 1], q[i * 4 + 2], q[i * 4 + 3]);
    }
    if (on) {
        fprintf(g_hle_log, "native: list nodes by type:");
        for (int i = 0; i < 16; i++)
            if (g_nodes_seen[i]) fprintf(g_hle_log, " %d:%u", i, g_nodes_seen[i]);
        fprintf(g_hle_log, "\nnative: GIF prims:");
        for (int i = 0; i < 8; i++)
            if (g_prims_seen[i]) fprintf(g_hle_log, " %d:%u", i, g_prims_seen[i]);
        fprintf(g_hle_log, "\nnative: AlphaBits draws:");
        for (int i = 0; i < 256; i++)
            if (g_alpha_seen[i]) fprintf(g_hle_log, " %02x:%u", i, g_alpha_seen[i]);
        fprintf(g_hle_log, "\n");
    }
    fflush(g_hle_log);
}

static int g_lod_flip_now = -1;            // HP2_LODFLIP's: 0 Original, 1 Maximum, -1 the setting's

static void native_scenery_log();           // the scenery's own loop (below): its numbers
static void depth_settle();                 // the sun's depth the game asked for, now (below, by HOOK_FetchVRAM)

// ---- the renderer's thread ----------------------------------------------------------------------------
// The lists are read on the game's thread, as they are handed over (native_read_list): they point all over the game's live data. What
// comes of them, the frame (NativeFrame: vertices, indices, draws, the textures decoded for it), is all the Vulkan side needs, and it
// reads nothing of the game's. So the finished frame goes to a thread that records and submits it while the game's thread is already at
// the next one. One frame in hand at most: the game's thread waits for the renderer's before it hands over another, and before it asks
// for the last frame's depth (the sun's flare). HP2_RENDERSYNC=1: drawn on the game's thread, as it was.
// A queue of one (2026-11-18, the user: "let the game stop waiting for the renderer"). With VSync and a rate that is not a whole
// number of pictures a frame (144, 165, 75 on such a screen) a frame takes the renderer two refreshes or three by turns, and the
// game, waiting for it at the hand-over and again for the sun's depth, had its own frames of uneven length: on a model of it
// (work/nshots/t5/sim_queue.py) 2300 of 5800 steps were held at 144 Hz. There a frame may now wait in a place of its own while
// the renderer finishes the one before, and the game's thread goes on; it waits only while that place is taken. The renderer,
// when a frame has waited for it more than 12.5 ms, leaves one picture out and so catches up (native_vk.cpp): a screen is never
// exactly its nominal rate, and the queue would otherwise fill and stay full. Everywhere else it is as it was: a rate of 60, 120,
// 240 has the same pictures every frame and holds the game evenly at the screen's own pace, where a queue would only add a frame
// of delay; without VSync the renderer keeps to the frame's own time by itself. HP2_NOQUEUE=1: never.
static NativeFrame g_out;                   // what the renderer's thread has: g_frame as it was at the hand-over
static NativeFrame g_next;                  // the queue's place: handed over while g_out was still in hand
static std::mutex g_render_mx;
static std::condition_variable g_render_cv;
static bool g_render_busy, g_render_started;
static bool g_next_full;                    // (under g_render_mx, as g_render_busy is)
static bool g_queue_now;                    // the game's thread: the frame handed over last went by the queue's rules
static const bool g_render_sync = getenv("HP2_RENDERSYNC") != nullptr;
static u32 g_seen_epoch;                    // g_native_epoch as this thread last took note of it
void ee_float_mode_here();
void pc_heap_report(u32 frame);

static void render_thread()
{
    stall_render_thread();
    phase_thread("renderer");
    cores_thread(CORE_RENDER);
    ee_float_mode_here();                   // the Vulkan side's own sums as they were on the game's thread: cut toward zero
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_render_mx);
            g_render_cv.wait(lock, [] { return g_render_busy; });
        }
        native_vk_draw(g_out);
        {
            std::lock_guard<std::mutex> lock(g_render_mx);
            if (g_next_full) {              // the one that waited: in hand at once
                std::swap(g_out, g_next);
                g_next_full = false;
            } else {
                g_render_busy = false;
            }
        }
        g_render_cv.notify_all();
    }
}

void native_render_wait()
{
    if (!g_render_started) return;
    Phase timed(PH_WAIT_RENDER);
    std::unique_lock<std::mutex> lock(g_render_mx);
    g_render_cv.wait(lock, [] { return !g_render_busy && !g_next_full; });
}

// The sun's depth, waited for no longer than it has to be (2026-11-26, the user: "the exact way"). See HOOK_FetchVRAM below.
static uint32_t g_hand_count;               // the game's thread: frames handed over (NativeFrame::handed)
static uint32_t g_depth_sent_no;            // (under g_render_mx) the last frame whose depth rects the GPU has on their own fence
void native_depth_sent(uint32_t handed)
{
    {
        std::lock_guard<std::mutex> lock(g_render_mx);
        g_depth_sent_no = handed;
    }
    g_render_cv.notify_all();
}
// The renderer made again for other settings (2026-11-26, the user's item 3): it took 0.1 to 4 s, the game's thread waited at the
// hand-over all that time, and the sound, which it feeds, went round the last two seconds of the music. Now, while it is at it, the
// game goes on: a frame it hands over then is not drawn (it would not be anyway: the renderer's cache and textures are gone, and the
// frames made before the game hears of that, NativeFrame::epoch, are not drawn either), its textures' uploads wait for the next
// frame that is handed over, and the picture stands till the renderer is back. Not while the player drives in a race (pc_car_input:
// the pause menu and the race's other menus are not driving): there the game is held as before, rather than run on with no picture.
// HP2_REBUILDHOLD=1: held always, as it was.
static bool g_rebuilding;                   // (under g_render_mx) the renderer's thread is in rebuild()
static std::vector<NativeTexUpload> g_carried;  // the game's thread: uploads of the frames not handed over, in the order they came
void native_rebuild_mark(bool on)
{
    {
        std::lock_guard<std::mutex> lock(g_render_mx);
        g_rebuilding = on;
    }
    g_render_cv.notify_all();
}

// the game's thread: till that frame's depth is with the GPU on its own, or the renderer has no frame in hand (a frame it did not
// draw, or one with its depth at the end as before: then all of it, as native_render_wait). False: the renderer is being made again,
// and the frame's depth is not there to read (that frame is not drawn: the words stay as they are, as they did when it was waited for)
static bool native_depth_wait(uint32_t handed)
{
    if (!g_render_started) return true;
    Phase timed(PH_WAIT_RENDER);
    std::unique_lock<std::mutex> lock(g_render_mx);
    g_render_cv.wait(lock, [handed] { return g_depth_sent_no == handed || (!g_render_busy && !g_next_full) || g_rebuilding; });
    return g_depth_sent_no == handed || (!g_render_busy && !g_next_full);
}

// A frame may wait for the renderer in the queue's place: VSync, pictures between the frames, and not the same number of them every
// frame (the rate as the renderer will have it, native_vk.cpp's picture_rate: no more than the screen's).
static bool queue_wanted()
{
    static const bool off = getenv("HP2_NOQUEUE") != nullptr;
    if (off || !g_frame.doubled || !g_cfg.vsync) return false;
    int rate = g_frame.pictures;
    const int hz = native_vk_screen_pace();
    if (hz && rate > hz) rate = hz;
    return rate > 60 && rate % 60 != 0;
}

// the frame to the renderer; g_frame is then one of those before it, to be emptied and filled again
static void hand_over()
{
    g_frame.handed = ++g_hand_count;
    if (g_render_sync) {
        native_vk_draw(g_frame);
        return;
    }
    const bool queue = queue_wanted();
    g_queue_now = queue;
    g_frame.queued = queue;
    g_frame.made_s = native_vk_clock();
    // the uploads of frames that were not handed over, before this one's (see g_rebuilding)
    static u32 not_drawn;
    if (!g_carried.empty()) {
        g_carried.insert(g_carried.end(), std::make_move_iterator(g_frame.uploads.begin()), std::make_move_iterator(g_frame.uploads.end()));
        g_frame.uploads.swap(g_carried);
        g_carried.clear();
    }
    static const bool hold = getenv("HP2_REBUILDHOLD") != nullptr;
    const bool may_go_on = !hold && !(pc_racing() && pc_car_input());
    bool dropped = false;
    {
        Phase timed(PH_WAIT_RENDER);
        std::unique_lock<std::mutex> lock(g_render_mx);
        auto room = [queue] { return queue ? !g_next_full : !g_render_busy && !g_next_full; };
        g_render_cv.wait(lock, [&] { return room() || (may_go_on && g_rebuilding); });
        if (!room()) {
            dropped = true;                 // the renderer is being made again: the game goes on
        } else if (!g_render_busy) {
            std::swap(g_frame, g_out);
            g_render_busy = true;
        } else {
            std::swap(g_frame, g_next);
            g_next_full = true;
        }
    }
    if (dropped) {
        if (!g_frame.obj_put.empty()) g_obj_lost = true;    // (the registry made again: obj_model)
        g_carried.swap(g_frame.uploads);    // (g_frame is emptied and filled again, as one handed over would be)
        g_frame.uploads.clear();
        not_drawn++;
        return;
    }
    if (not_drawn) {
        fprintf(g_hle_log, "native: %u frames went on while the renderer was made again (not drawn); their textures went with this one\n", not_drawn);
        not_drawn = 0;
    }
    if (!g_render_started) {
        g_render_started = true;
        std::thread(render_thread).detach();
    }
    g_render_cv.notify_all();
}

// The 2D layer in a picture between two frames (the user, 2026-11-15: "the HUD's lines"). The game draws it 60 times a second: a
// message sliding in, the needle of the rev counter, a dot on the map stood still in the pictures between and jumped with the frame.
// A draw of the layer has the game's object that drew it and its place among that object's (g_hud_draws, from g_packet_who): the
// same object's same poly a frame before is where it comes from, and the picture between has its vertices on the way (a second
// copy halfway, NativeDraw::mid_verts, which the renderer puts on the line for any picture). An object goes as a whole or not at
// all: one that was not there a frame before, that has another number of polys now (a text grown longer), or that went further than
// kHudJump in the frame (put somewhere else, not moved there) is drawn as the frame has it.
// It was done by looks till 2026-11-18: a draw was "the same" as one of the frame before with the same texture, vertex count and
// places in the texture within 40 pixels. But the HUD's text comes a letter a packet, so that was "the same letter near by": where a
// text changed, its letters came from the same letters of the next place or the next row (a tester on a 144 Hz screen: the labels
// in the list of racers blink). hp2.ini's hud_smooth=0: the layer as the game draws it, in every picture.
// Its colour on the way too (2026-12-10, the user's "Чини и цвет"): the copy halfway has the mean of the two frames' colours and the
// draw native.vert's MID_W (the copy's w 1: the same straight line for the place), so a fade goes between the game's frames as well
// (the menus' pulse: 128 -> 0 in 0.5 s); an object still in its place with another colour has the copy for its colour alone. One
// that was all clear a frame before and shows now comes as the frame has it, as a new one: nothing of it was there to come from.
// The menus' pulse (tHighlightAnimation::Animate) leaves its copy of the row's text drawn after the pulse, clear and at twice the
// size, and at the next pulse the same copy is the row's size and whole: taken as moved, the pictures before that frame had it
// whole and shrinking from twice the size onto the row (the user: "starts with a hop, not by coming in smoothly").
struct HudSeen {
    u64 group;
    u32 index, first, count;                // first: in g_hud_prev (the frame before) or in the frame's own list (this one)
    u32 draw, tex;
    float mx = 0, my = 0;                   // the object's way in its frame (the mean of its vertices'); 0: not known, or none
};
static std::vector<HudSeen> g_hud_seen;     // the frame before, by group and index
// The menus' running line (pcmenu.cpp, HOOK_BlurbAnimate; issue 45) as one piece. The game prints the whole line and leaves the
// object where it is, so its letters come here the same every frame; as the packet is read (before a wide picture narrows the 2D),
// they are all moved at once by `gone` whole pixels of the picture and cut to the line's place, `place` pixels from its first letter:
// a quad past an end of it is shortened to it, its s with it (run_line_move). The user, 2026-12-01, after three tries that moved the
// object itself, each frame's letters laid out anew and cut to the GS's sixteenths each its own way, a wave along the line: "what stops
// you making the line one element of the shader and turning that, not the letters?" A first try of this cut the line in native.vert
// and took it on the way between two frames there: the line was gone as soon as it ran (the same evening). Then the pictures between
// left it where the frame has it: whole pixels 60 times a second. Since 2026-12-11 (the user's "Сделать плавной") it has a second
// copy halfway, moved and cut the same way (run_line_move), and slides between the frames as one piece.
struct HudWhole {
    u32 object, frame;
    float moved, gone, place;               // pixels of the picture
    float home;                             // where the line starts, in the menus' 640 across
    float left;                             // where its first letter stands in the target this frame (run_line_move)
    u32 left_frame = ~0u;                   // the frame `left` is of
    // A window by the menus' 640 across (lo, hi; hi 0: none): the line is cut to it wherever its letters stand, not to `place` from
    // its first letter. A menu row's label and the game's pulse of it (a copy that swells from the row): the pulse's first letter
    // is not the row's, so the row's own window is told for both (pcmenu.cpp row_runs_frame; the user, 2026-12-08).
    float lo = 0, hi = 0;
};
static std::vector<HudWhole> g_hud_whole;   // the lines told of lately, one entry an object
void native_hud_whole(u32 object, float moved, float gone, float place, float home, float lo, float hi)
{
    for (HudWhole &h : g_hud_whole)
        if (h.object == object) {
            h.frame = g_frame_no, h.moved = moved, h.gone = gone, h.place = place, h.home = home, h.lo = lo, h.hi = hi;
            return;
        }
    g_hud_whole.erase(std::remove_if(g_hud_whole.begin(), g_hud_whole.end(), [](const HudWhole &h) { return h.frame + 2 < g_frame_no; }),
                      g_hud_whole.end());
    g_hud_whole.push_back({object, g_frame_no, moved, gone, place, home, 0.0f, ~0u, lo, hi});
}
static const HudWhole *hud_whole_of(u32 object)
{
    for (const HudWhole &h : g_hud_whole)
        if (h.object == object && h.frame + 2 >= g_frame_no) return &h;
    return nullptr;
}
static std::vector<NativeVertex> g_hud_prev;
// the running line a packet of the 2D layer is of, told of this frame
static HudWhole *run_line_now(u32 data)
{
    const u32 id = LW(g_target);
    if (id != 0 && id != 3) return nullptr;
    const auto who = g_packet_who.find(data);
    if (who == g_packet_who.end() || who->second.group >> 60 != 1) return nullptr;
    HudWhole *h = const_cast<HudWhole *>(hud_whole_of((u32)who->second.group));
    return h && h->place > 0 ? h : nullptr;            // (place 0: the line said it does not run now)
}
// As the packet is read, in the target's numbers: the line `gone` pixels of the picture to the left, all its vertices at once, and cut
// to its place: from where its first letter stands, `place` pixels of the picture's 4:3 middle to the right. The line comes a letter a
// packet (six vertices) in its order, so the place is the line's, taken from the first of its packets in the frame (its first letter,
// before it is moved), never a packet's own: taken from each packet it cut every letter at its own left edge, and the line was gone
// as soon as it ran (the user, 2026-12-01: "the line vanishes instead of moving"; speed.log: "6 vertices" each). (Its `home` by the
// menus' 640 times the target's width over 640 from the offset `ox` comes 0.6 of the target right of the first letter, 3 pixels at
// 4K: only if no letter came first.) A quad (upright, s along x) with a vertex past an end has it put on the end and its s moved by
// as much; a quad all past it is left with no width. Then a wide picture narrows it as anything else.
// Above 60 (2026-12-11, the user's "Сделать плавной"): a second copy halfway, the line `moved / 2` short of where the frame has it and
// cut to the same place, for the pictures between (NativeDraw::mid_verts, kMidWFlag with w 1: the screen's straight line). The line
// is still one piece in every picture: all its letters go by the same part of a pixel, no wave; a quad cut at an edge in one copy
// and not in the other keeps its s with its x (both go on the same line), so the letters keep their place in the texture.
static void run_line_move(u32 data, u32 first, size_t first_draw, float ox)
{
    HudWhole *h = run_line_now(data);
    const int w43 = native_vk_width43();
    const size_t n = g_frame.vertices.size() - first;
    const float target_w = (float)LW(g_target + 0x1c);
    if (!h || w43 <= 0 || !n || !(target_w > 0)) return;
    const float per_px = target_w / (float)w43;                           // the target's units a pixel of the picture's 4:3 middle
    NativeVertex *v = &g_frame.vertices[first];
    float right0 = v[0].x, left0 = v[0].x;
    for (size_t i = 0; i < n; i++) left0 = std::min(left0, v[i].x), right0 = std::max(right0, v[i].x);
    if (h->left_frame != g_frame_no) h->left = n % 6 == 0 ? left0 : ox + h->home * (target_w / 640.0f), h->left_frame = g_frame_no;
    float left = h->left, right = left + h->place * per_px;
    const float way = h->gone * per_px;
    if (h->hi > h->lo) left = ox + h->lo * (target_w / 640.0f), right = ox + h->hi * (target_w / 640.0f);
    const bool halfway = g_double_now && g_cfg.hud_smooth && h->moved > 0 && n % 6 == 0;
    static std::vector<NativeVertex> letters;               // as the game laid them out, for the copy halfway
    if (halfway) letters.assign(v, v + n);
    size_t cut = 0, gone_quads = 0;
    const auto move_cut = [&](NativeVertex *line, float by) {
        for (size_t i = 0; i < n; i++) line[i].x -= by;
        if (n % 6 == 0)
            for (size_t at = 0; at < n; at += 6) {
                NativeVertex *q = line + at;
                size_t lo = 0, hi = 0;
                for (size_t i = 1; i < 6; i++) {
                    if (q[i].x < q[lo].x) lo = i;
                    if (q[i].x > q[hi].x) hi = i;
                }
                const float x0 = q[lo].x, x1 = q[hi].x;
                if (!(x1 > x0) || (x0 >= left && x1 <= right)) continue;
                const float s_per_x = (q[hi].s - q[lo].s) / (x1 - x0);
                if (line == v) {
                    if (x1 <= left || x0 >= right) gone_quads++;
                    else cut++;
                }
                for (size_t i = 0; i < 6; i++) {
                    const float to = std::clamp(q[i].x, left, right);
                    q[i].s += (to - q[i].x) * s_per_x;
                    q[i].x = to;
                }
            }
    };
    move_cut(v, way);
    if (halfway) {
        const u32 m0 = (u32)g_frame.vertices.size();
        g_frame.vertices.insert(g_frame.vertices.end(), letters.begin(), letters.end());
        v = &g_frame.vertices[first];
        NativeVertex *w = &g_frame.vertices[m0];
        move_cut(w, (h->gone - 0.5f * h->moved) * per_px);
        for (size_t i = 0; i < n; i++) w[i].w = 1.0f;       // (MID_W's ratio: the straight line)
        for (size_t i = first_draw; i < g_frame.draws.size(); i++) {
            NativeDraw &d = g_frame.draws[i];
            if (d.indexed || d.ranges || d.first < first || (size_t)d.first + d.count > (size_t)first + n) continue;
            d.mid_first = m0 + (d.first - first);
            d.mid_verts = true;
            d.flags |= kMidWFlag;
        }
    }
    static int told;
    if (h->gone > 0 && told < 6) {
        told++;
        fprintf(g_hle_log, "menus: running line %08x: %zu vertices at %.1f..%.1f of the target, place %.1f..%.1f, moved %.1f (%.1f px of %d), "
                           "%zu quads cut, %zu out of the place%c", (u32)h->object, n, left0, right0, left, right, way, h->gone, w43, cut, gone_quads, 10);
    }
}
static const float kHudJump = 64.0f;
static void hud_between()
{
    static std::vector<HudSeen> now;
    static std::vector<NativeVertex> now_verts;
    static const bool audit = getenv("HP2_HUDAUDIT") != nullptr;
    now.clear();
    now_verts.clear();
    if (!g_double_now || !g_cfg.hud_smooth) {
        g_hud_seen.clear();
        g_hud_prev.clear();
        g_hud_draws.clear();
        g_hud_strangers.clear();
        return;
    }
    for (const HudDraw &h : g_hud_draws) {
        if (h.draw >= g_frame.draws.size()) continue;
        const NativeDraw &d = g_frame.draws[h.draw];
        if ((d.target != 0 && d.target != 3) || !d.count || d.indexed || d.ranges || d.mid_verts || (d.flags & kPartFlag)) continue;
        now.push_back({h.group, h.index, (u32)now_verts.size(), d.count, h.draw, h.tex, 0.0f, 0.0f});
        now_verts.insert(now_verts.end(), g_frame.vertices.begin() + d.first, g_frame.vertices.begin() + d.first + d.count);
    }
    std::stable_sort(now.begin(), now.end(), [](const HudSeen &a, const HudSeen &b) { return a.group != b.group ? a.group < b.group : a.index < b.index; });
    int groups = 0, moved = 0, recolours = 0, still = 0, fresh = 0, other = 0, jumped = 0, moved_draws = 0;
    float furthest = 0;
    const bool tell = audit && g_frame_no % 120 == 0;
    std::string told;                       // HP2_HUDAUDIT: what became of each object that is not standing still
    for (size_t a = 0; a < now.size();) {
        size_t b = a;
        while (b < now.size() && now[b].group == now[a].group) b++;
        groups++;
        // the same object a frame before
        const auto less = [](const HudSeen &h, u64 group) { return h.group < group; };
        const auto was = std::lower_bound(g_hud_seen.begin(), g_hud_seen.end(), now[a].group, less);
        size_t n = 0;
        while (was + n != g_hud_seen.end() && was[n].group == now[a].group) n++;
        bool same = n == b - a;
        for (size_t k = 0; same && k < n; k++) same = was[k].index == now[a + k].index && was[k].count == now[a + k].count;
        float far = 0;
        bool recoloured = false, clear_before = true, clear_now = true;
        double wx = 0, wy = 0;
        u32 nv = 0;
        if (same)
            for (size_t k = 0; k < n; k++)
                for (u32 i = 0; i < was[k].count; i++) {
                    const NativeVertex &p = g_hud_prev[was[k].first + i], &q = now_verts[now[a + k].first + i];
                    far = std::max(far, std::max(fabsf(p.x - q.x), fabsf(p.y - q.y)));
                    recoloured |= p.r != q.r || p.g != q.g || p.b != q.b || p.a != q.a;
                    clear_before &= p.a == 0;
                    clear_now &= q.a == 0;
                    wx += q.x - p.x, wy += q.y - p.y, nv++;
                }
        const bool appeared = same && clear_before && !clear_now;       // all clear a frame before: as a new one
        // Further than kHudJump in the frame: moved there all the same if it was on its way the frame before, the same way and not
        // much slower (2026-12-11, the user's "По прошлому кадру": a screen or a line coming in fast is not put somewhere else). A
        // jump from standing, or back the other way (the highlight from the last row to the first), is put there, as before.
        const float mx = nv ? (float)(wx / nv) : 0.0f, my = nv ? (float)(wy / nv) : 0.0f;
        for (size_t k = a; k < b; k++) now[k].mx = mx, now[k].my = my;
        bool on_its_way = false;
        if (same && far > kHudJump) {
            const float px = was[0].mx, py = was[0].my, lp = sqrtf(px * px + py * py), lc = sqrtf(mx * mx + my * my);
            on_its_way = lp > 0.5f && lc > 0.0f && mx * px + my * py > 0.5f * lp * lc && lc <= 3.0f * lp + kHudJump;
        }
        if (tell && !(same && far < 0.01f && !recoloured)) {
            char line[160];
            snprintf(line, sizeof line, " [%s x%zu %s %.1f]", now[a].tex ? (const char *)host(now[a].tex + 8) : "-", b - a,
                     !same ? (n ? "resized" : "new") : appeared ? "appeared" : far > kHudJump && !on_its_way ? "jumped" : far < 0.01f ? "recoloured" : "moved", far);
            told += line;
        }
        if (const HudWhole *line = hud_whole_of((u32)now[a].group); line && line->place > 0) {  // a running line: as the frame has it
            still++;
            a = b;
            continue;
        }
        if (!same || appeared) {
            (n && !appeared ? other : fresh)++;
            if (n && !appeared) still60(S60_RESHAPED, now[a].tex, (u32)(b - a));
        } else if (far < 0.01f && !recoloured) still++;
        else if (far > kHudJump && !on_its_way) jumped++, still60(S60_JUMPED, now[a].tex, (u32)(b - a));
        else {
            (far < 0.01f ? recolours : moved)++;
            furthest = std::max(furthest, far);
            for (size_t k = 0; k < n; k++) {
                NativeDraw &d = g_frame.draws[now[a + k].draw];
                const u32 m0 = (u32)g_frame.vertices.size();
                g_frame.vertices.resize((size_t)m0 + d.count);
                for (u32 i = 0; i < d.count; i++) {
                    const NativeVertex &p = g_hud_prev[was[k].first + i];
                    NativeVertex v = g_frame.vertices[d.first + i];
                    v.x = 0.5f * (p.x + v.x), v.y = 0.5f * (p.y + v.y);
                    v.r = (u8)((p.r + v.r + 1) >> 1), v.g = (u8)((p.g + v.g + 1) >> 1), v.b = (u8)((p.b + v.b + 1) >> 1), v.a = (u8)((p.a + v.a + 1) >> 1);
                    v.w = 1.0f;                     // (MID_W's ratio: the same straight line for the place)
                    g_frame.vertices[m0 + i] = v;
                }
                d.mid_first = m0;
                d.mid_verts = true;
                d.flags |= kMidWFlag;
                moved_draws++;
            }
        }
        a = b;
    }
    if (tell) {
        int layer = 0;
        for (const NativeDraw &d : g_frame.draws) layer += (d.target == 0 || d.target == 3) && d.count;
        fprintf(g_hle_log, "hudaudit: frame %u: the layer has %d draws, %zu of them owned, in %d objects: %d moved, %d recoloured (%d draws, %.1f pixels at the most), "
                           "%d still, %d new, %d of another size, %d jumped; with no owner:", g_frame_no, layer, now.size(), groups, moved, recolours, moved_draws, furthest,
                           still, fresh, other, jumped);
        for (const auto &t : g_hud_strangers) fprintf(g_hle_log, " %s %d", t.first.c_str(), t.second);
        fprintf(g_hle_log, "; not still:%s%c", told.c_str(), 10);
    }
    g_hud_strangers.clear();
    g_hud_draws.clear();
    g_hud_seen.swap(now);
    g_hud_prev.swap(now_verts);
}

// the world's transparent strips sorted by the port (stage 6: "the world's transparent strips sorted by the port", below)
struct AlphaEntry {
    u32 seq;                                // its turn among the queued (equal depths: the later first, as the game's list has it)
    u32 target, order, z;                   // the view's render target; its texture's RenderingOrder (7 at most); the depth as a key
    u32 info, material, parameter, data, qwords, local, light;      // what its key's list would have had
};
static std::vector<AlphaEntry> g_alpha_q;    // queued since the last AttachAlphaPolys
static u32 g_alpha_seq;
void native_end_frame()
{
    log_frame();
    // for the next frame's lists: eGetRenderTarget, eRenderTarget::GetTextureInfo. gp-24920 has swapped by now
    g_rvm_target = pc_call(0x105848, 7);
    g_rvm_texture = g_rvm_target ? pc_call(0x105aa0, g_rvm_target) : 0;
    g_prev_target = LW(g_pc_ctx->r[28].w[0] - 24920);
    g_prev_texture = g_prev_target ? pc_call(0x105aa0, g_prev_target) : 0;
    u32 falloff = LW(0x32f6d0);             // pTextureInfoSpecularFalloff
    g_frame.road_specular = falloff ? native_texture(falloff, g_frame_no) : nullptr;
    g_frame.road_mode = g_frame.road_specular ? native_tex_mode(*g_frame.road_specular) : 0;
    // The blend of the race's sphere map pass over a gloss map (VU1's kick 0x31c) is five words the game keeps (0x32f70c on:
    // A, B, C, D, FIX), put into ALPHA by eDisplayFrame's header (0x10b0a0). As the disc has them: 0, 2, 1, 1, 0x10, which is
    // 0x58, Cs Ad + Cd: the map added by the gloss the first pass left. The Chrome Cars cheat (the game's render mode 12, a list
    // of words it overwrites: pcsettings.cpp, cheat_words) makes them 2, 2, 1, 0, 0x80: (0 - 0) Ad + Cs, the map itself over the
    // paint. The pass is the renderer's own here, so it has to ask (the user, 2026-11-24: "I see nothing of Chrome Cars").
    g_frame.chrome = LW(0x32f70c) == LW(0x32f710) && LW(0x32f718) == 0;
#ifdef HP2_DEBUGCAM
    {
        bool pc_photo_chrome();
        g_frame.photo_chrome = pc_photo_chrome();
    }
#endif
    // eDisplayFrame's ESTAGE_FECARS: in the frontend (CurrentGameFlowState 3) the game downloads pTextureInfoCarSelectEnvMap to VRAM 10240 every
    // frame and the cars' environment pass reads it, not the sphere map a race left behind
    u32 car_env = LW(0x330544) == 3 ? LW(0x32f6d8) : 0;      // CurrentGameFlowState (gp-21420), pTextureInfoCarSelectEnvMap (gp-25112)
    g_frame.env_override = car_env ? native_texture(car_env, g_frame_no) : nullptr;
    g_frame.env_mode = g_frame.env_override ? native_tex_mode(*g_frame.env_override) : 0;
    u32 env = pc_call(0x105848, 8);
    u32 env_info = env ? pc_call(0x105aa0, env) : 0;
    g_frame.env_linear = !env_info || LB(env_info + 0x6f) != 0;
    memcpy(g_frame.samples, host(0x2d7130), sizeof g_frame.samples);            // ReflectionSamples
    // The rects StuffSun asked for this frame: gp-24684 is this frame's queue by now (ExecuteRenderStageQueue swapped them)
    g_frame.depth_rects.clear();
    u32 stage_head = LW(g_pc_ctx->r[28].w[0] - 24684) + 2128;
    for (u32 n = LW(stage_head); n != stage_head && g_frame.depth_rects.size() < 16; n = LW(n))
        g_frame.depth_rects.push_back({(int)LH(n + 20), (int)LH(n + 22), (int)LH(n + 24), (int)LH(n + 26)});
    memcpy(g_frame.back_samples, host(0x2d9158), sizeof g_frame.back_samples);  // BackReflectionSamples
    native_texture_take_time(g_frame.tex_ms, g_frame.tex_decoded);
    if (g_lod_flip_now >= 0 && pc_racing()) {
        static double verts[2], draws[2];
        static int n[2];
        verts[g_lod_flip_now] += (double)(g_frame.strip_vertices + g_frame.vertices.size());
        draws[g_lod_flip_now] += (double)g_frame.draws.size();
        n[g_lod_flip_now]++;
        if (n[0] + n[1] >= 600 && n[0] && n[1]) {
            fprintf(g_hle_log, "native: lodflip: Original %.0f vertices, %.0f draws; Maximum %.0f vertices, %.0f draws\n", verts[0] / n[0], draws[0] / n[0],
                    verts[1] / n[1], draws[1] / n[1]);
            verts[0] = verts[1] = draws[0] = draws[1] = 0;
            n[0] = n[1] = 0;
        }
    }
    mid_resolve();
    resolve_wide_2d();
    drawn_shifts_end();
    hud_between();
    shadow_end();
    ao_end();
    bloom_end();
    prev_end();
    window_cursor_frame();
    native_texture_take_uploads(g_frame.uploads);
    g_frame.movie_bars = !g_frame.wide && movie_white_now(g_frame_no);     // this frame drew the EA logo (movie_hd.h)
    g_frame.number = g_frame_no;
    {   // the frame's length as the game has it: its real time step (gp-19596, set by PrepareRealTimestep from the ticker)
        const u32 bits = LW(g_pc_ctx->r[28].w[0] - 19596);
        memcpy(&g_frame.step_s, &bits, 4);
    }
    g_frame.dumping = native_dumping_now();
    g_frame.epoch = g_seen_epoch;
    idx_send();
    geo_check_frame();
    clip_check_frame();
    g_frame.geo_indexed = g_geo;
    g_frame.cache_top = cache_used();
    depth_settle();                         // the sun's depth of the frame before, if StuffSun did not take it: before that frame's rects go
    hand_over();
    memwatch_frame();
    pc_heap_report(g_frame_no);
    stall_test();             // HP2_HEAPLOG
    g_aspect_now = pc_aspect();
    g_frame.list_ms = 0;
    // the GPU's cache is not what this thread took it for (a frame did not reach it): this side of it emptied. The frames made
    // meanwhile are not drawn (NativeFrame::epoch).
    if (const u32 epoch = g_native_epoch.load(); epoch != g_seen_epoch) {
        cache_flush();
        g_seen_epoch = epoch;
    }
    // the next frame's cache: emptied before it can fill up within a frame
    const u32 cap = native_vk_cache_vertices();
    const u32 margin = std::min<u32>(1536 * 1024, cap / 2);
    // emptied for want of room (not for a new size): the renderer hears of it with the next frame, and asks for a larger buffer
    const u32 for_room = cap && cap == g_cache_cap && cache_used() + margin > cap ? cache_used() : 0;
    // the strips by indices or not: by the setting and the GPU, changed between frames only, with the cache emptied
    static const bool geo_wanted = (getenv("HP2_GEOINDEX") ? atoi(getenv("HP2_GEOINDEX")) != 0 : kGeoDefault) && g_ranged;
    const bool geo = geo_wanted && native_vk_geo_ok();
    if (cap != g_cache_cap || cache_used() + margin > cap || geo != g_geo) {
        if (g_cache_top || cap != g_cache_cap || geo != g_geo) cache_flush();
        g_geo = geo;
        g_cache_cap = cap;
    }
    g_frame.dyn_base = g_cache_cap;
    g_frame.uploads.clear();
    g_frame.indices.clear();
    g_frame.ranges.clear();
    g_runs.clear();
    g_run_ranges.clear();
    g_run_strips.clear();
    g_frame.strip_vertices = 0;
    g_frame.cache_short = for_room;
    g_frame.fresh.clear();
    g_frame.fresh_runs.clear();
    if (g_frame_no % 600 == 0 && getenv("HP2_NATIVELOG")) {
        fprintf(g_hle_log, "native: vertex cache %u of %u vertices used, %llu hits, %llu new, %llu emptyings%s\n", g_cache_top, g_cache_cap,
                (unsigned long long)g_cache_hits, (unsigned long long)g_cache_misses, (unsigned long long)g_cache_flushes, g_cache_off ? " (off)" : "");
        u64 faults;
        u32 watched, busy;
        memwatch_stats(&faults, &watched, &busy);
        fprintf(g_hle_log, "native: strips by address: %llu of the hits; %u pages watched, %u left alone, %llu watches taken off by writes\n",
                (unsigned long long)g_seen_hits, watched, busy, (unsigned long long)faults);
        fprintf(g_hle_log, "native: direct output%s: %llu strips in %llu runs so far, %llu runs gone the long way, %llu nodes of another frame\n", direct_on() ? "" : " (off)",
                (unsigned long long)g_direct_strips, (unsigned long long)g_direct_runs, (unsigned long long)g_direct_slow, (unsigned long long)g_direct_stale);
        if (g_direct_check) fprintf(g_hle_log, "native: directcheck: %llu runs compared, %llu not the same\n", (unsigned long long)g_direct_checked, (unsigned long long)g_direct_bad);
        native_scenery_log();
        u64 tex_vouched, tex_summed, tex_bad;
        native_texture_watch_stats(&tex_vouched, &tex_summed, &tex_bad);
        fprintf(g_hle_log, "native: textures asked for: %llu known unchanged by their pages, %llu summed", (unsigned long long)tex_vouched, (unsigned long long)tex_summed);
        if (getenv("HP2_TEXWATCHCHECK")) fprintf(g_hle_log, "; texwatchcheck: %llu not what their sum says", (unsigned long long)tex_bad);
        fputc(10, g_hle_log);
        if (g_cache_checking) fprintf(g_hle_log, "native: vcachecheck: %llu hits not what they should be\n", (unsigned long long)g_cache_check_bad);
    }
    g_frame_no++;
    g_frame.vertices.clear();
    g_frame.draws.clear();
    g_frame.packs.clear();
    g_frame.cams.clear();                   // (the scene's catalog)
    g_frame.locals.clear();
    g_cam_in.clear();
    g_cat_frame = g_native_catalog.load(std::memory_order_relaxed);
    // the world's objects by the card: with the catalog (the camera apart), the renderer's pass, the cache by indices
    g_obj_frame = g_cat_frame && objects_on() && g_native_objects.load(std::memory_order_relaxed) && g_geo && g_ranged && g_cache_cap && !g_cache_off;
    g_frame.obj_put.clear();
    g_frame.obj_put_at.clear();
    g_frame.obj_insts.clear();
    g_frame.obj_cone.clear();
    g_frame.obj_size.clear();
    g_frame.obj_jobs.clear();
    g_frame.obj_spins.clear();
    g_frame.obj_bins.clear();
    g_frame.obj_order.clear();
    g_frame.obj_strips = 0;
    g_frame.obj_parts.clear();
    g_frame.obj_idx = 0;
    g_frame.obj_stats = NativeObjStats();
    g_frame.obj_stats.alpha_lost = (u32)g_alpha_q.size();       // (queued, no walk came: counted with the next frame's)
    g_alpha_q.clear();
    g_alpha_seq = 0;
    g_obj_light_of.clear();
    g_obj_bin_of.clear();
    g_obj_proj_insts = g_obj_proj_jobs = g_obj_proj_strips = g_obj_proj_idx = 0;
    g_obj_proj_cone = 0;
    g_car_job_from.clear();
    g_frame.casters.clear();
    g_frame.shadows.clear();
    g_frame.lights.clear();
    g_frame.fx.clear();
    g_packet_spans.clear();
    g_packet_who.clear();
    g_packet_edge.clear();
    g_hud_times.clear();
    g_hud_draws.clear();
    g_wide_2d.clear();
    g_drawn_pieces.clear();
    g_light_ctx = g_light_mat = 0;
    g_light = -1;
    g_target = g_pack = g_local = g_mode = g_texture = 0;
    g_pack_stale = true;
    g_pack_slot = -1;
    g_state_kept.have = false;
    g_clip_new = true;
    memset(&g_stat, 0, sizeof g_stat);
    memset(g_by_target, 0, sizeof g_by_target);
}

// ---- the world's transparent strips sorted by the port (stage 6 of the user's plan of 15:33; 2026-12-11 22:40, his «Этап 6») -------
// Before, each alpha strip in sight of a card's object went into the game's lists as the game's RenderStrips puts it: an alpha key
// (eNewAlphaSortKey) with the strip's depth (GetAABBZDepth: the view's z of its box's middle), its own list with the local-world
// matrix, the light context, the material and the strip's node; AttachAlphaPolys sorted the target's keys (SortAlphaKeys) and the
// reader read each key's list. Now the world's are the port's: the game's thread queues each strip with the game's own depth
// (obj_alpha_queue), no key and no node, and the reader puts them among the game's own keys (the cars' glass, the particles, the
// polygons) in the order the game's sort gives (RadixSortAlphaKeys): by the texture's RenderingOrder (7 at most) first, then far to
// near by the depth as a float, equal depths the later first. Each is drawn as its key's list would have drawn it (alpha_emit: the
// target, AttachAlphaPolys's context flag, the pack of the target's first key's bias level, the texture, the matrix, the light, the
// strip by the vertex cache), and the reader's state is put back for the game's next key. The sort is the processor's (the plan's
// "first by the processor"); onto the card when the other transparent things are records too.
// HP2_OBJALPHA=0: the game's keys, as before.
struct AlphaKeyAt {
    u32 target, order, z;
};
static std::unordered_map<u32, AlphaKeyAt> g_alpha_keys;   // the game's keys of the walk, by their list
static bool g_alpha_walk;
static u32 g_alpha_read;                    // the game's keys read in the walk (none of many: the game drew no alpha this time)
static u32 g_alpha_at[16], g_alpha_end[16], g_alpha_pack[16];      // per target: the next of the sorted queue, its end, its pack
static bool obj_alpha_on()
{
    static const bool on = !(getenv("HP2_OBJALPHA") && atoi(getenv("HP2_OBJALPHA")) == 0);
    return on;
}
// a float's bits as a key that sorts as the float does (RadixSortAlphaKeys: the negative ones before, the larger ones further on)
static u32 alpha_zkey(u32 bits) { return (bits & 0x80000000u) ? ~bits : bits | 0x80000000u; }
static u32 alpha_order(u32 info)
{
    const u32 ro = (u32)(s32)(s8)LB(info + 41);    // TextureInfo::RenderingOrder, a char: a negative one is over 7
    return ro > 7 ? 7 : ro;
}
// the pack AttachAlphaPolys gives a key of this texture (BiasLevel; in the frontend the first pack is the second)
static u32 alpha_pack_of(u32 rt, u32 info)
{
    u32 p0 = LW(rt + 140);
    const u32 p1 = LW(rt + 144), p2 = LW(rt + 148);
    if (LW(0x330544) == 3) p0 = p1;         // (CurrentGameFlowState: GAMEFLOW_STATE_IN_FRONTEND)
    const s32 bias = (s8)LB(info + 117);
    return bias == 1 ? p1 : bias == 2 ? p2 : p0;
}
// one queued strip drawn as its key's list would have drawn it, the reader's state put back after
static void alpha_emit(const AlphaEntry &e)
{
    const u32 s_target = g_target, s_target_ptr = g_target_ptr, s_mode = g_mode, s_pack = g_pack, s_local = g_local;
    const u32 s_ctx = g_light_ctx, s_mat = g_light_mat, s_tex = g_texture, s_draw_target = g_draw_target;
    const MidOwner *const s_owner = g_owner;
    const bool s_poly = g_node_poly;
    const u32 rt = 0x2cfd50 + e.target * 176;      // eGetRenderTarget
    const s32 ro = (s8)LB(e.info + 41);
    u32 flag = LB(e.info + 79) ? (ro <= 2 ? 3u : 1u) : 2u;     // AttachAlphaPolys's context: IsAnySemitransparencyFlag, RenderingOrder
    if (!LW(0x32f778)) flag &= ~2u;         // (eGetZWriteState: CurrentZWriteState off, no z writes)
    g_list_serial++;                        // (strip_state's kept state: a list of its own)
    g_target = g_target_ptr = rt;
    g_mode = flag;
    g_pack = g_alpha_pack[e.target] ? g_alpha_pack[e.target] : alpha_pack_of(rt, e.info);
    g_pack_stale = true;
    g_texture = e.info;
    g_local = e.local;
    if (e.light) g_light_ctx = e.light;     // (an unlit model's list has none: the one before stays, as the reader had it)
    // (no material: SetLightMaterial of 0 on a new list adds no node, and the material before stays, as the reader had it)
    if (e.material) g_light_mat = e.material + (LW(g_pc_ctx->r[28].w[0] - 21424) ? 256 : 192);
    g_owner = nullptr;
    g_node_poly = false;
    update_clip();
    g_clip_new = true;
    if (main_target() && g_pack && g_local) {
        g_draw_target = LW(g_target);
        add_strip(e.data, e.qwords & 0xffff, e.parameter & 0xffff);     // (the node's halves, as rs_add_data stores them)
    }
    g_target = s_target, g_target_ptr = s_target_ptr, g_mode = s_mode, g_pack = s_pack, g_local = s_local;
    g_light_ctx = s_ctx, g_light_mat = s_mat, g_texture = s_tex, g_draw_target = s_draw_target, g_owner = s_owner, g_node_poly = s_poly;
    g_list_serial++;
    g_pack_stale = true;
    update_clip();
    g_clip_new = true;
}
static void alpha_flush(u32 t)
{
    while (g_alpha_at[t] < g_alpha_end[t]) {
        alpha_emit(g_alpha_q[g_alpha_at[t]++]);
        g_frame.obj_stats.alpha_after++;
    }
}
// AttachAlphaPolys's start: the queue sorted, the game's keys known by their lists (their order is the game's sort's; the keys are
// read target after target, each target's in that order)
static void alpha_walk_begin(Ctx &c)
{
    g_alpha_walk = false;
    if (g_alpha_q.empty()) return;
    g_pc_ctx = &c;
    std::stable_sort(g_alpha_q.begin(), g_alpha_q.end(), [](const AlphaEntry &a, const AlphaEntry &b) {
        if (a.target != b.target) return a.target < b.target;
        if (a.order != b.order) return a.order < b.order;
        if (a.z != b.z) return a.z > b.z;   // far first
        return a.seq > b.seq;
    });
    for (u32 t = 0; t < 16; t++) g_alpha_at[t] = g_alpha_end[t] = 0, g_alpha_pack[t] = 0;
    for (u32 i = 0; i < g_alpha_q.size();) {
        const u32 t = g_alpha_q[i].target;
        u32 k = i;
        while (k < g_alpha_q.size() && g_alpha_q[k].target == t) k++;
        if (t < 16) g_alpha_at[t] = i, g_alpha_end[t] = k;
        else g_frame.obj_stats.alpha_lost += k - i;
        i = k;
    }
    g_alpha_keys.clear();
    for (u32 t = 0; t < 15; t++) {
        // the game's keys of the target, and the first of its walk (with the queue's): its bias level's pack is the target's
        const u32 rt = 0x2cfd50 + t * 176;
        u32 first_info = 0, first_order = 8, first_z = 0, n = 0;
        for (u32 key = LW(0x2c94a8 + t * 12); key && n < 65536; key = LW(key), n++) {
            const u32 active = LW(key + 8), info = active ? LW(active + 8) : 0;
            if (!info) continue;
            const AlphaKeyAt at = {t, alpha_order(info), alpha_zkey(LW(key + 12))};
            g_alpha_keys[LW(key + 4)] = at;
            if (at.order < first_order || (at.order == first_order && at.z > first_z)) first_info = info, first_order = at.order, first_z = at.z;
        }
        if (g_alpha_at[t] < g_alpha_end[t]) {
            const AlphaEntry &e = g_alpha_q[g_alpha_at[t]];
            if (e.order < first_order || (e.order == first_order && e.z >= first_z)) first_info = e.info;
        }
        if (first_info) g_alpha_pack[t] = alpha_pack_of(rt, first_info);
    }
    g_frame.obj_stats.alpha_keys += (u32)g_alpha_keys.size();
    g_alpha_read = 0;
    g_alpha_walk = true;
}
// a list read in the walk: a key's; what of the queue comes before it is drawn first (and the rest of the targets before its)
static void alpha_walk_list(u32 list)
{
    const auto it = g_alpha_keys.find(list);
    if (it == g_alpha_keys.end()) return;
    const AlphaKeyAt k = it->second;
    g_alpha_read++;
    for (u32 t = 0; t < k.target; t++) alpha_flush(t);
    u32 &at = g_alpha_at[k.target];
    while (at < g_alpha_end[k.target]) {
        const AlphaEntry &e = g_alpha_q[at];
        if (e.order > k.order || (e.order == k.order && e.z < k.z)) break;      // the key's turn
        at++;
        alpha_emit(e);
        g_frame.obj_stats.alpha_merged++;
    }
}
static void alpha_walk_end()
{
    // (the game's walk read none of its keys: its textures were not all in the GS's memory, and it drew no alpha; nor the world's)
    if (g_alpha_walk && !g_alpha_keys.empty() && !g_alpha_read)
        for (u32 t = 0; t < 16; t++) g_frame.obj_stats.alpha_lost += g_alpha_end[t] - g_alpha_at[t], g_alpha_at[t] = g_alpha_end[t];
    if (g_alpha_walk)
        for (u32 t = 0; t < 16; t++) alpha_flush(t);
    g_alpha_walk = false;
    g_alpha_q.clear();
}

void HOOK_AttachAlphaPolys__FP9eDmaChainT0(Ctx &c, void (*orig)(Ctx &))
{
    Phase timed(PH_POLYS);
    alpha_walk_begin(c);
    orig(c);
    alpha_walk_end();
}

void HOOK_AttachDmaDataListMain__FP9eDmaChainP12eDmaDataListP8DMAState(Ctx &c, void (*orig)(Ctx &))
{
    // What the game does next is to turn the list into packets for VU1 and the GS, and nothing reads those: the list is what is drawn.
    // HP2_KEEPPACKETS=1 builds them all the same.
    const auto t0 = std::chrono::steady_clock::now();
    Phase timed(PH_LISTS);
    if (g_alpha_walk) alpha_walk_list(c.r[5].w[0]);     // (the world's transparent strips the port sorted: those before this key)
    native_read_list(c.r[5].w[0]);
    g_frame.list_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    static const bool keep = getenv("HP2_KEEPPACKETS") != nullptr;
    if (keep) orig(c);
}

// The body's flicker, on both renderers. In a race with fewer than two point lights near, retail leaves
// light_positions[1] and [2] unwritten: the lighter gets directions from the stack, up to 1e29. Their colour is 0,
// and on VU1 0 times anything is 0; on a PC the same product can be a NaN. So a light without a colour gets no direction.
// eLightContext: LocalColourMatrix +0, LocalDirectionMatrix +0x40 (a light's direction down lane i), LocalLightPositions +0x80.
void HOOK_elSetupLightContext__FP13eLightContextP8bMatrix4T1P8bVector4P5eView(Ctx &c, void (*orig)(Ctx &))
{
    u32 lc = c.r[4].w[0];
    orig(c);
    if (!lc) return;
    static const bool log = getenv("HP2_NATIVELOG") != nullptr;
    for (u32 i = 1; i < 3; i++) {
        if (LW(lc + i * 16) || LW(lc + i * 16 + 4) || LW(lc + i * 16 + 8)) continue;
        for (u32 row = 0; row < 3; row++) {
            if (log) {
                u32 bits = LW(lc + 0x40 + row * 16 + i * 4);
                float v;
                memcpy(&v, &bits, 4);
                if (!(v >= -2.0f && v <= 2.0f)) g_light_garbage++;
            }
            SW(lc + 0x40 + row * 16 + i * 4, 0);
        }
        for (u32 k = 0; k < 3; k++) SW(lc + 0x80 + i * 16 + k * 4, 0);
    }
}

void HOOK_AttachTextureEnvDirect__FP9eDmaChainP11TextureInfo(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    g_texture = c.r[5].w[0];
    g_clip_new = true;
    orig(c);
}

// ---- what is laid over the view ---------------------------------------------------------------
static const u32 kFogPalette = 0x2da780, kFocusPalettes = 0x2db380, kDrawFog = 0x32faa0, kFogMode1 = 0x32fa98, kFogMode2 = 0x32fa9c;

// eGetView: a player's view, if it and its target are active
static u32 active_view_target(u32 id)
{
    u32 view = pc_call(0x107c90, id);
    if (!view || !LB(view + 4)) return 0;
    u32 target = LW(view + 48);
    return target && LW(target + 8) ? target : 0;
}

static NativeFx &add_fx(int kind, u32 target)
{
    g_frame.fx.emplace_back();
    NativeFx &f = g_frame.fx.back();
    f.at = (u32)g_frame.draws.size();
    f.kind = (u8)kind;
    f.darken = false;
#ifdef HP2_DEBUGCAM
    f.photo = 0;
#endif
    f.rect[0] = (float)(s32)LW(target + 0x14);
    f.rect[1] = (float)(s32)LW(target + 0x18);
    f.rect[2] = (float)(s32)LW(target + 0x1c);
    f.rect[3] = (float)(s32)LW(target + 0x20);
    return f;
}

// ---- Shadows: High and Very High (Options > Graphics > Shadows; the user, 2026-11-15) -----------------------------
// The game's two shadows of a car are polygons of CarRenderInfo::Render (0x120ef8), made anew every frame in the world's own space:
//  - from the sun (texture SHADOWRAMP; 0x121d70 on): the corners of the car's collision box moved along the sun's ray to the car's
//    height, their convex outline, each point of it dropped onto the terrain, the corners rounded (0x120c00), a fan and a soft rim.
//    Its strength is 90 by the sunlight where the car is (the car's light context +212: none below 0.4). Not in the mirror, not
//    for a car at its third level of detail or lower, fading at the second by the car's size in the PS2's pixels;
//  - the patch under the car (texture <car>_SHADOWIG; 0x122454 on): a grid of 4 x 4 over the terrain.
// At High the port draws both itself, where the frame's lists have them:
//  - the patch is laid over the picture by the picture's own depth (NativeShadow, kind 0): every pixel whose place in the world is
//    under the polygon, a little above or below it, takes the texture there. It lies on the kerb, the grass, another car;
//  - the sun's shadow is the car's own outline (kind 1): the car's opaque draws are drawn once more as the sun sees them into the
//    car's cell of a map that keeps the furthest of them along the ray (NativeShadowCaster; the ray is the game's own, 0x120d60),
//    and every pixel of the picture further along that ray than the car is in its shadow. It is made for every car a view draws,
//    the mirror's too, whatever its level of detail, and fades by the car's size on the real picture (the renderer's part);
//  - the game's polygons of both kinds are then left out of the players' views and the mirror. A car there is no cell for (more
//    than 32 at once), or one whose body was not drawn, keeps the game's.
// The players' views get them at the place of the first such polygon in the lists (an effect over the picture, FX_SHADOW, as the
// fog is one); the mirror after all the rest of it. Very High (Maximum till 2026-11-26) is High with a map of twice the size and the
// tunnels' lamps (Ultra, twice that again, removed 2026-12-04 on the user's word).
static int shadows_level()
{
    static const char *env = getenv("HP2_SHADOWS");
    // a race's only: the showroom and the menus keep the game's own (the user, 2026-11-17: the port's shadow is not wanted there)
    if (!pc_racing()) return 0;
    return env ? atoi(env) : g_cfg.shadows;
}
// the working build's Shadows: Optimized (4; 2026-12-02, the user's word): High's in the players' views, the game's own in the mirror
// (its polygons as the PS2 draws them: shadow_poly, shadow_caster), the soft edge by half the taps (native_vk.cpp, mode bit 13)
static bool shadows_mirror_ps2() { return shadows_level() == 4; }
// The cars take no shadow from the sun at all, their own or another's, as on the PS2 (2026-12-17: Optimized at 18:17 on the user's
// «упрощай optimized как в оригинале без теней на машинах»; High and Very High too at his «давай попробуем сборку без самозатенения
// на High Very High»): a view's shadows are laid before its first car's draw (shadow_end). The cars' own shading from the map
// (2026-12-17, native.frag's SELF) was removed on his word after he saw it make the shadows flicker («удаляй его ... из игры и из very
// high»)
static bool shadows_before_cars() { return shadows_level() != 0; }

static const int kShadowCells = 32;                 // the map is 8 x 4 cells, a car each (native_vk.cpp, kShadowAcross)
// A cell is so many metres either way of the car, and along the ray, at the least: a car's own are larger if the car is (shadow_car;
// they were these for every car till 2026-11-17, and a bus or a truck was cut at the cell's edge and at its depth)
static const double kShadowReach = 3.4, kShadowDeep = 4.0;
// The soft edge (native_shadow.frag): it reaches so many metres either way of the outline for each metre, along the ray, that the
// car is above the place, no less than kShadowSoftLeast and no more than kShadowSoftMost. (It was 0.05 everywhere.) hp2.ini's
// shadow_softness, a percent, makes the first and the last wider or narrower.
static const double kShadowSoftRise = 0.07, kShadowSoftLeast = 0.012, kShadowSoftMost = 0.12;
struct ShadowCar {
    u32 info;                               // the CarRenderInfo
    float pose[16];
    double light[16];                       // the world to the car's cell: x and y -1..1, the third 0..1 away from the sun
    double reach, deep;                     // the cell is so many metres either way of the car, and twice so many along the ray
    int cell;                               // -1: none left
    u32 cast_verts[16];                     // by the target's number: the vertices of the car's draws there that can cast
    float strength;                         // 90 by the sunlight, over 128; below 0: not known yet
    u32 made;                               // by the target's number: its shadow from the sun is among the frame's
    int patch[16];                          // by the target's number: its patch among the frame's shadows, -1: none
    bool moves;                             // MidOwner's: where the car was a frame before
    float move[16];
    double radius;                          // a ball about the car's middle (pose + half a metre up) that holds all of it
    double bottom;                          // the world's height of the lowest point of its collision box (HP2_SHADOWDEBUG)
    float lo[3], hi[3];                     // its collision box's points' own box, in the car's own space (NativeShadow::foot)
    struct Lamp {                           // Very High and Ultra: one of its tunnel lamps ("the tunnels' lamps" below)
        double clip[16];                    // the world to the lamp's cell: x, y -1..1 over w, the third K (z - n) over w = z
        double n, k, tn, fade;              // the near distance, K, the half-width's tangent; where its shadow has faded out
        double size;                        // how wide the lamp is, metres: the soft edge
        double scale;                       // how much of its light counts (lamps_pick)
        double at[3];                       // where it is
        double cut[4];                      // where its shadow ends (lamp_cut), in the world: a x + b y + c z <= d; 0, 0, 0, 1: nowhere
        int cell;                           // of the lamps' cells, 0..kLampCells-1
    } lamp[4];                              // kLampsPerCar
    int block;                              // its lamps' block in the frame's lights (lamps_pick); -1: none
    int lamps;                              // how many of lamp[] there are
    u32 lamp_made;                          // by the target's number: its lamps' shadows are among the frame's
    float tunnel;                           // how much the sun is hidden from it, 0..1 (lamps_tunnel): its shadow is so much less
    float roofed;                           // how much it is under a roof: the lamps' shadows are so much
    bool roof_known;                        // its ground was found (else the lamps' shadows stay as they were)
};
static std::vector<ShadowCar> g_shadow_cars;        // this frame's, a car once whatever views draw it
// Whose each of g_frame.casters is: the car and the view its draw is of. A car goes into its cell of the map once, by one view's
// draws of it, and that used to be the first view that drew it. With two players the first is player 1's view, where player
// 2's car and the traffic about it are far off: drawn in fewer triangles, or not at all in one frame and there in the next. So
// the outline of the shadows in player 2's view changed with what player 1's view happened to draw (the user, 2026-11-23:
// "in split screen the shadow flickers, for player 2"). Every view's draws are written down now, and at the frame's end the
// map keeps, for each car, those of the view that drew most of it (shadow_end): the one it is nearest in.
struct CasterOf {
    u16 car;
    u8 target;
};
static std::vector<CasterOf> g_caster_of;
static bool g_shadow_fx[16];                        // by the target's number: its FX_SHADOW is queued
static u32 g_shadow_rvm_at = ~0u;                   // the mirror: the draw its first shadow polygon stood before; ~0: none yet
// A shadow's own space to the picture (the inverse of NativeShadow::to, made beside it in doubles), for the part of the view the
// shadow can fall on at all (shadow_end): g_frame.shadows' own order
struct ShadowFrom {
    double now[16], mid[16];
    bool has_mid;
};
static std::vector<ShadowFrom> g_shadow_from;
// the patch whose polygons are being read: all its corners so far, for the plane through them (shadow_poly)
static struct {
    int shadow;                             // among g_frame.shadows; -1: none
    u32 n;
    float x[256], y[256], z[256];
    double map[6];                          // u and v by x and y: u = map[0] x + map[1] y + map[2], v the next three
} g_patch = {-1};

static void shadow_frame()
{
    g_shadow_cars.clear();
    g_caster_of.clear();
    g_shadow_from.clear();
    g_patch.shadow = -1;
    g_shadow_rvm_at = ~0u;
    memset(g_shadow_fx, 0, sizeof g_shadow_fx);
}

static inline void mul_d(double out[16], const double a[16], const double b[16])       // columns: out = a * b
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) out[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

// ---- The tunnels' lamps (Shadows: Very High and Ultra; the user, 2026-11-25, Very High since 2026-11-26) ------------------------
// A car in a tunnel gets the shadows of the lamps that light it most, made the way the sun's is: the car's draws once more as
// the lamp sees them, now in perspective, into a cell of the map's own rows for the lamps (native_vk.cpp), and the picture's pixels
// further from the lamp than the car are in its shadow (native_shadow.frag, lamps). The sun's shadow is gone under a roof (lamps_tunnel).
// The lamps are the ones on the tunnels' ceilings that one sees: the track's flares (LoaderLightList, 0x114f38, links each pack of
// them into the list at gp - 24272: the count at +48, the flares listed from +56, 80 bytes each, its name at +16 and x y z at +48),
// those named for a tunnel (EF_TunnelA, EF_TunnEL_A). They all face down. The game's own lights of kind 2 (the list at gp - 24264:
// the pack's header has them at +20 and their count at +24, 96 bytes each, the kind at +36, the name at +0, x y z at +48) are no
// lamps one sees: points the game lights a car's body by, two at most, 1 to 4 metres below and aside of the lamps, on two of the
// locations one between the two lamps of a pair across the tunnel; and they reach 7 to 13 metres, so a shadow by their weight was
// there only with the lamp all but over the car, falling under it (the user, 2026-11-25: "still very faint"). They are the lamps
// only where a track has no tunnel flares.
// How the shadows of several lamps lie over each other (the user, 2026-11-26: "the shadow jumps from one lamp to the next and
// makes an ugly fan"; the shadows are to change fast, as in the tunnels of Hot Pursuit 2010, and lie over each other rightly).
// A shadow is the light of one lamp that does not reach a place. Each place of the road has the light off the walls and the light
// of every lamp near; the car hides some of them from it, and the place is darker by what it lost over what it had:
//     darker by  lost / (walls + all the lamps' light),  lost = the sum of each lamp's light there times how much of it is hidden
// So every lamp near casts its shadow at once, each as strong as its light at that place (how far the lamp is from the place, and
// how the place faces it), where one lamp of three is hidden the place is a little darker, under the car where all are hidden it
// is dark, and a lamp that comes into the set or leaves it has next to no light there then: no shadow jumps. One pass a car does
// it all (native_shadow.frag, lamps): with its four lamps (the most light where the car is) the place's light is all theirs.
// Before (2026-11-25): one shadow from the lamp of the most light, a second one only while they handed over, a pair of lamps across
// the tunnel as one source in their middle; before that each lamp's shadow by its share of the light at the car alone.
static const int kLampsPerCar = 4;
static const int kLampCells = 64;                   // the map's rows for the lamps: 16 x 4 cells of half a car's cell (native_vk.cpp)
static const double kLampAmbient = 0.0165;        // the light off the walls, as a lamp's at 7.8 metres: one lamp 4.5 metres over the
                                                    // road casts a shadow 0.75 dark under the car (the sun's is 90 / 128)
static const double kLampNear = 8.0, kLampFar = 20.0;
static const double kLampSize = 0.4;                // how wide a lamp is, in metres: its shadow's soft edge
static const double kLampPair = 0.0;                // two lamps nearer than this, each the other's nearest, are one: none now, each
                                                    // lamp of a pair casts its own (it was 10.5 till 2026-11-26)
static const double kLampFade = 12.0;               // how far beyond the car the shadow lies before it is gone, metres along the ray
struct TunnelLamp {
    double at[3];
};
static std::vector<TunnelLamp> g_lamps;
struct LampSource {
    double at[3];
    double size;                                    // how wide, metres
};
static std::vector<LampSource> g_sources;           // what casts the shadows: g_lamps, the pairs as one
// The roofs a track draws over its tunnels' road and its ground has not (track_roofs.h, made by tools/recomp/make_track_roofs.py:
// location 4's cave, TRN_SECTION70_CAVERN and _MINE_PROP, over 17% of its tunnel road; the user, 2026-11-25): the set of the
// location whose tunnel lamp the loaded track has. A triangle: its corners, its box across the ground, its plane (a x + b y + c z = d)
struct DrawnRoof {
    float v[9];
    float box[4];
    double plane[4];
};
static std::vector<DrawnRoof> g_drawn_roofs;
static u32 g_lamps_sig = 0, g_lamps_frame = ~0u;

static bool lamps_on()
{
    static const char *env = getenv("HP2_LAMPSHADOWS");
    return shadows_level() >= 2 && !(env && atoi(env) == 0);     // Very High (the user, 2026-11-26; Ultra, 3, gone 2026-12-04)
}

static bool tunnel_name(u32 at)
{
    char name[33] = {};
    memcpy(name, host(at), 32);
    for (int k = 0; k + 5 <= 32 && name[k]; k++)
        if (!_strnicmp(name + k, "unnel", 5)) return true;
    return false;
}

// the lamps of the packs the game has: read anew when the packs change
static void lamps_read(u32 gp)
{
    if (g_lamps_frame == g_frame_no) return;
    g_lamps_frame = g_frame_no;
    const auto ok = [](u32 a, u32 n) { return a >= 0x100000 && a < 0x2000000 && n < 0x2000000 - a && !(a & 3); };
    const u32 lights = gp - 24264, flares = gp - 24272;
    if (!ok(flares, 16)) return;
    u32 sig = 0x9e3779b9u;
    int guard = 0;
    for (u32 h = LW(lights); h != lights && ok(h, 28) && guard < 64; h = LW(h), guard++) sig = sig * 31 + h + LW(h + 24) * 7;
    guard = 0;
    for (u32 h = LW(flares); h != flares && ok(h, 64) && guard < 64; h = LW(h), guard++) sig = sig * 31 + h + LW(h + 48) * 13;
    if (sig == g_lamps_sig) return;
    g_lamps_sig = sig;
    g_lamps.clear();
    const auto real = [](float v) { return v == v && fabsf(v) < 1.0e6f; };
    guard = 0;
    for (u32 h = LW(flares); h != flares && ok(h, 64) && guard < 64; h = LW(h), guard++) {
        const u32 count = LW(h + 48), list = h + 56;
        u32 node = LW(list);
        for (u32 i = 0; i < count && i < 4096 && node != list && ok(node, 80); i++, node = LW(node)) {
            float p[3];
            memcpy(p, host(node + 48), 12);
            if (real(p[0]) && real(p[1]) && real(p[2]) && tunnel_name(node + 16)) g_lamps.push_back({{p[0], p[1], p[2]}});
        }
    }
    const size_t flared = g_lamps.size();
    guard = 0;
    for (u32 h = LW(lights); !flared && h != lights && ok(h, 28) && guard < 64; h = LW(h), guard++) {
        const u32 at = LW(h + 20), count = LW(h + 24);
        if (count > 8192 || !ok(at, count * 96)) continue;
        for (u32 i = 0; i < count; i++) {
            const u32 r = at + i * 96;
            if (*(const u8 *)host(r + 36) != 2 || !tunnel_name(r)) continue;
            float p[3];
            memcpy(p, host(r + 48), 12);
            if (real(p[0]) && real(p[1]) && real(p[2])) g_lamps.push_back({{p[0], p[1], p[2]}});
        }
    }
    // the sources: a pair across is one, in its middle
    g_sources.clear();
    std::vector<int> nearest(g_lamps.size(), -1);
    std::vector<double> nearest_d(g_lamps.size(), 1e30);
    for (size_t i = 0; i < g_lamps.size(); i++)
        for (size_t j = 0; j < g_lamps.size(); j++) {
            if (j == i) continue;
            const double dx = g_lamps[j].at[0] - g_lamps[i].at[0], dy = g_lamps[j].at[1] - g_lamps[i].at[1], dz = g_lamps[j].at[2] - g_lamps[i].at[2];
            const double e = sqrt(dx * dx + dy * dy + dz * dz);
            if (e < nearest_d[i]) nearest_d[i] = e, nearest[i] = (int)j;
        }
    for (size_t i = 0; i < g_lamps.size(); i++) {
        const int j = nearest[i];
        const bool pair = j >= 0 && nearest[j] == (int)i && nearest_d[i] < kLampPair;
        if (pair && j < (int)i) continue;               // made with the first of the two
        LampSource s;
        s.size = kLampSize;
        for (int k = 0; k < 3; k++) s.at[k] = g_lamps[i].at[k];
        if (pair) {
            for (int k = 0; k < 3; k++) s.at[k] = 0.5 * (g_lamps[i].at[k] + g_lamps[j].at[k]);
            s.size = std::max(kLampSize, nearest_d[i]);
        }
        g_sources.push_back(s);
    }
    // the drawn roofs of this location, if any
    g_drawn_roofs.clear();
    for (int k = 0; k < kTrackRoofSets; k++) {
        bool here = false;
        for (const TunnelLamp &l : g_lamps)
            if (fabs(l.at[0] - kTrackRoofs[k].lamp[0]) < 0.5 && fabs(l.at[1] - kTrackRoofs[k].lamp[1]) < 0.5 && fabs(l.at[2] - kTrackRoofs[k].lamp[2]) < 0.5)
                here = true;
        if (!here) continue;
        for (int t = 0; t < kTrackRoofs[k].triangles; t++) {
            DrawnRoof r;
            memcpy(r.v, kTrackRoofs[k].corners + t * 9, sizeof r.v);
            r.box[0] = std::min(std::min(r.v[0], r.v[3]), r.v[6]), r.box[1] = std::min(std::min(r.v[1], r.v[4]), r.v[7]);
            r.box[2] = std::max(std::max(r.v[0], r.v[3]), r.v[6]), r.box[3] = std::max(std::max(r.v[1], r.v[4]), r.v[7]);
            const double e1[3] = {r.v[3] - (double)r.v[0], r.v[4] - (double)r.v[1], r.v[5] - (double)r.v[2]};
            const double e2[3] = {r.v[6] - (double)r.v[0], r.v[7] - (double)r.v[1], r.v[8] - (double)r.v[2]};
            r.plane[0] = e1[1] * e2[2] - e1[2] * e2[1], r.plane[1] = e1[2] * e2[0] - e1[0] * e2[2], r.plane[2] = e1[0] * e2[1] - e1[1] * e2[0];
            r.plane[3] = r.plane[0] * r.v[0] + r.plane[1] * r.v[1] + r.plane[2] * r.v[2];
            const double l = sqrt(r.plane[0] * r.plane[0] + r.plane[1] * r.plane[1] + r.plane[2] * r.plane[2]);
            if (!(l > 1e-9)) continue;
            for (double &c : r.plane) c /= l;
            g_drawn_roofs.push_back(r);
        }
    }
    if (getenv("HP2_NATIVELOG"))
        fprintf(stderr, "[native] tunnel lamps: %zu (%s), %zu sources, %zu drawn roofs\n", g_lamps.size(), flared ? "the flares" : "the lights",
                g_sources.size(), g_drawn_roofs.size());
}


// What is over the car, for its shadows (Very High and Ultra; the user, 2026-11-25: "the sun's shadow is cast in the tunnels too", "for every
// car, the traffic too"). The game's lighting has no roofs: the sunlight its zones give a car (ELAmbient_..., what the sun's shadow
// goes by) is 0.7 in a tunnel as on the open road. The game's ground has them. Every car keeps the track's collision about it in
// its TopologyCoordinate (the Car's +1312; the Car is the CarRenderInfo's first word): the box it was fetched for at +0 (x, y
// least) and +8 (x, y most; GetElevation fetches anew outside it), and SetInterestBBox (0x151d30) fills it with up to 160 polygons
// from +32, the ground first (flags at the polygon's +10 with neither 2 nor 8; their count at +676), the walls next (2; +680), what
// is overhead last (8, the tunnels' ceilings; +684), all of them +672. A polygon (as GetElevation, 0x152070, reads it): its
// corners' count at +9, its box at +20 (x, y least) and +28 (x, y most), its corners at +48 (x, y, z, w; 16 bytes each), its plane
// at +112 (a, b, c, d: a x + b y + c z = d). A place is in it when no side has it outside: (y1 - y0)(x - x0) - (x1 - x0)(y - y0)
// <= 0 for the sides 0-1, 1-2, 3-0, and 2-3 with four corners; a ceiling goes round the other way, >= 0 (the first build missed
// that and found no roof in any tunnel). The ground under a place is the highest of the ground's polygons there no more than a
// metre above the car (the game's own rule), and more the further the place is from the car, for a road going up (kRoofRise).
// Only read: GetElevation itself keeps the polygon it found last (+688) and fetches the ground anew outside its box, so it is not
// called here for cars the game does not call it for. A car whose polygons do not reach has no ground found and keeps its shadows.
// The tracks' files (2026-11-25, all 30): on every route through a tunnel its ceilings are over all the road under its lamps but on
// location 4's (93%); a route that goes round a tunnel has no road under its lamps at all.
//  - The sun's shadow: a ray from a metre over the ground towards the sun (the ray the car's own shadow is cast along, 0x120d60),
//    and anything of the ground or a ceiling it meets kRoofLeast metres or more up hides the sun. So at a tunnel's mouth the
//    shadow goes on as far in as the sun shines, and under a bridge it is out only where the bridge's own shadow is. Where the ray
//    leaves the car's box before it is as high as the roof straight above, what is past the box is not known: the roof straight
//    above says then.
//  - The lamps' shadows: only under a roof, straight above (the tunnel's), for out under the sky the day lights the road a hundred
//    to a thousand times over what a lamp does (road luminance in sun some 3,000 to 8,000 cd/m2; a tunnel's interior 2 to 10).
//    A tunnel lamp right over a place stands in for a ceiling, only for a car that has no ceilings at all in its box.
// Five places, the car's middle and two metres to either side of it along both its axes, and each car's results eased in over a
// sixth of a second, so a shadow fades as the car goes in and out and takes no steps.
// Before this, the same day: the tunnels' lamps (the sun's shadow out within 6 to 12 metres of their chain; it went out a few
// metres before a mouth, and not under a bridge), and the game's own reverb areas of its SoundScape (0x317c80, 124 bytes each, the
// count at gp - 18084; dropped before a build: half of location 1's tunnels and all of location 2's lie in none, their outlines are
// a few corners over hundreds of metres, some are under the open sky, and location 6's SA02_Tunnel has no triangles at all).
static const double kRoofLeast = 2.5;               // metres above the ground: a car is no taller than that
static const double kRoofMost = 60.0;               // and no roof is further up than this
static const double kRoofLamp = 5.0;               // a tunnel lamp within this across the ground, over the place, is a roof too
static const double kRoofRise = 0.25;              // the ground may be so much higher for each metre from the car (a road uphill)
static const double kRoofEase = 0.1;               // of the way to the new result each frame: a sixth of a second at 60
static struct RoofProbe {
    u32 list = 0, all = 0, ground = 0, walls = 0, over = 0;
    double carx = 0, cary = 0, carz = 0;
    float box[4] = {};                              // what the car's polygons are known for: x, y least, x, y most
    bool valid = false;
    // a polygon's height at x, y, if x, y is in it
    static bool at(u32 p, double x, double y, double &h)
    {
        float box[4], v[16], plane[4];
        memcpy(box, host(p + 20), 16);
        if (x < box[0] || x > box[2] || y < box[1] || y > box[3]) return false;
        memcpy(v, host(p + 48), 64);
        memcpy(plane, host(p + 112), 16);
        const int corners = *(const s8 *)host(p + 9);
        const auto side = [&](int i, int j) {
            return ((double)v[j * 4 + 1] - v[i * 4 + 1]) * (x - v[i * 4]) - ((double)v[j * 4] - v[i * 4]) * (y - v[i * 4 + 1]);
        };
        const double s0 = side(0, 1), s1 = side(1, 2), s2 = side(3, 0), s3 = corners == 4 ? side(2, 3) : s0;
        const double most = std::max(std::max(s0, s1), std::max(s2, s3)), least = std::min(std::min(s0, s1), std::min(s2, s3));
        if (!(most <= 0.0 || least >= 0.0) || !(fabsf(plane[2]) > 0.05f)) return false;
        h = ((double)plane[3] - plane[0] * x - plane[1] * y) / plane[2];
        return h == h && fabs(h) < 1e6;
    }
    u32 polygon(u32 i) const { return LW(list + i * 4); }
    // a drawn roof's height at x, y, if x, y is in it (and the roof is not standing up)
    static bool drawn_at(const DrawnRoof &r, double x, double y, double &h)
    {
        if (x < r.box[0] || x > r.box[2] || y < r.box[1] || y > r.box[3] || !(fabs(r.plane[2]) > 0.05)) return false;
        const float *v = r.v;
        const double d1 = ((double)v[3] - v[0]) * (y - v[1]) - ((double)v[4] - v[1]) * (x - v[0]);
        const double d2 = ((double)v[6] - v[3]) * (y - v[4]) - ((double)v[7] - v[4]) * (x - v[3]);
        const double d3 = ((double)v[0] - v[6]) * (y - v[7]) - ((double)v[1] - v[7]) * (x - v[6]);
        if (!((d1 >= 0 && d2 >= 0 && d3 >= 0) || (d1 <= 0 && d2 <= 0 && d3 <= 0))) return false;
        h = (r.plane[3] - r.plane[0] * x - r.plane[1] * y) / r.plane[2];
        return true;
    }
    bool wall(u32 i) const { return i >= ground && i < ground + walls; }
    // the ground under x, y; false: none known there
    bool floor_at(double x, double y, double &floor) const
    {
        if (!valid) return false;
        const double rise = 1.0 + kRoofRise * sqrt((x - carx) * (x - carx) + (y - cary) * (y - cary));
        floor = -1e30;
        double h;
        for (u32 i = 0; i < ground; i++)
            if (at(polygon(i), x, y, h) && h < carz + rise && h > floor) floor = h;
        return floor > -1e29;
    }
    // how high a roof is straight over x, y (the lowest), above the ground there; 0: none. `lamps`: a tunnel lamp right over it
    // counts (only for a car with no ceilings in its box)
    double roof_at(double x, double y, double floor, bool lamps) const
    {
        double lowest = 0, h;
        for (u32 i = 0; i < all; i++)
            if (!wall(i) && at(polygon(i), x, y, h) && h >= floor + kRoofLeast && h <= floor + kRoofMost && (!lowest || h - floor < lowest))
                lowest = h - floor;
        for (const DrawnRoof &r : g_drawn_roofs)
            if (drawn_at(r, x, y, h) && h >= floor + kRoofLeast && h <= floor + kRoofMost && (!lowest || h - floor < lowest)) lowest = h - floor;
        if (lamps && !over)
            for (const TunnelLamp &l : g_lamps) {
                const double dx = l.at[0] - x, dy = l.at[1] - y, dz = l.at[2] - floor;
                if (dx * dx + dy * dy < kRoofLamp * kRoofLamp && dz >= kRoofLeast && dz <= 12.0 && (!lowest || dz < lowest)) lowest = dz;
            }
        return lowest;
    }
    // 1 or 0: whether the sun is hidden from a metre over the ground at x, y, along `sun` (towards it, unit)
    int sun_hidden(double x, double y, double floor, const double sun[3]) const
    {
        const double o[3] = {x, y, floor + 1.0};
        for (u32 i = 0; i < all; i++) {
            if (wall(i)) continue;
            const u32 p = polygon(i);
            float plane[4];
            memcpy(plane, host(p + 112), 16);
            const double towards = plane[0] * sun[0] + plane[1] * sun[1] + plane[2] * sun[2];
            if (!(fabs(towards) > 1e-6)) continue;
            const double t = (plane[3] - (plane[0] * o[0] + plane[1] * o[1] + plane[2] * o[2])) / towards;
            if (!(t > 0.2)) continue;
            const double hx = o[0] + sun[0] * t, hy = o[1] + sun[1] * t, hz = o[2] + sun[2] * t, up = hz - floor;
            double h;
            if (up >= kRoofLeast && up <= kRoofMost && at(p, hx, hy, h)) return 1;
        }
        for (const DrawnRoof &r : g_drawn_roofs) {
            const double towards = r.plane[0] * sun[0] + r.plane[1] * sun[1] + r.plane[2] * sun[2];
            if (!(fabs(towards) > 1e-6)) continue;
            const double t = (r.plane[3] - (r.plane[0] * o[0] + r.plane[1] * o[1] + r.plane[2] * o[2])) / towards;
            if (!(t > 0.2)) continue;
            const double hx = o[0] + sun[0] * t, hy = o[1] + sun[1] * t, up = o[2] + sun[2] * t - floor;
            if (!(up >= kRoofLeast && up <= kRoofMost) || hx < r.box[0] || hx > r.box[2] || hy < r.box[1] || hy > r.box[3]) continue;
            // the place the ray meets the triangle's plane: in the triangle? (by its own corners, so a wall of the cave counts too)
            const float *v = r.v;
            const double c1[3] = {v[3] - (double)v[0], v[4] - (double)v[1], v[5] - (double)v[2]};
            const double c2[3] = {v[6] - (double)v[0], v[7] - (double)v[1], v[8] - (double)v[2]};
            const double q[3] = {hx - v[0], hy - v[1], o[2] + sun[2] * t - v[2]};
            const double d00 = c1[0] * c1[0] + c1[1] * c1[1] + c1[2] * c1[2], d01 = c1[0] * c2[0] + c1[1] * c2[1] + c1[2] * c2[2];
            const double d11 = c2[0] * c2[0] + c2[1] * c2[1] + c2[2] * c2[2];
            const double d20 = q[0] * c1[0] + q[1] * c1[1] + q[2] * c1[2], d21 = q[0] * c2[0] + q[1] * c2[1] + q[2] * c2[2];
            const double den = d00 * d11 - d01 * d01;
            if (!(fabs(den) > 1e-12)) continue;
            const double b1 = (d11 * d20 - d01 * d21) / den, b2 = (d00 * d21 - d01 * d20) / den;
            if (b1 >= 0 && b2 >= 0 && b1 + b2 <= 1) return 1;
        }
        // none met: but past the car's box nothing is known. Where the ray leaves it lower than the roof straight above, that says
        const double roof = roof_at(x, y, floor, false);
        if (!roof || !(sun[2] > 1e-3)) return 0;
        const double across = sqrt(sun[0] * sun[0] + sun[1] * sun[1]);
        if (across < 1e-6) return 0;
        double leave = 1e30;                        // how far across the ground to the box's edge
        for (int k = 0; k < 2; k++) {
            if (sun[k] > 1e-9) leave = std::min(leave, (box[2 + k] - o[k]) / sun[k] * across);
            else if (sun[k] < -1e-9) leave = std::min(leave, (box[k] - o[k]) / sun[k] * across);
        }
        const double height = 1.0 + std::max(leave, 0.0) * sun[2] / across;
        return height < roof ? 1 : 0;
    }
} g_probe;

// each car's results, eased (kRoofEase): by the CarRenderInfo
struct RoofEased {
    float lamps, sun;
    u32 frame;
};
static std::unordered_map<u32, RoofEased> g_roof_eased;

// The probe at the car, this frame, not eased: how much of it is under a roof straight above (`roofed`) and, with `sun` given (the
// way to the sun), out of the sun (the return), both 0..1. False: its ground was not found. The lamps' shadows (lamps_tunnel).
static bool roof_probe(Ctx &c, u32 info, const float pose[16], const double *sun, float &roofed_part, float &hidden_part)
{
    roofed_part = hidden_part = 0.0f;
    g_probe.valid = false;
    lamps_read(c.r[28].w[0]);
    const auto ok = [](u32 a, u32 n) { return a >= 0x100000 && a < 0x2000000 && n < 0x2000000 - a && !(a & 3); };
    if (!ok(info, 4)) return false;
    const u32 car = LW(info);
    if (!ok(car, 1312 + 692)) return false;
    const u32 topo = car + 1312;
    const u32 all = LW(topo + 672), ground = LW(topo + 676), walls = LW(topo + 680), over = LW(topo + 684);
    if (all > 160 || ground + walls + over != all || !all) return false;
    float carpos[4];
    memcpy(carpos, host(car + 96), 16);
    if (!(fabsf(carpos[0]) < 1e6f && fabsf(carpos[1]) < 1e6f && fabsf(carpos[2]) < 1e6f)) return false;
    const u32 list = topo + 32;
    for (u32 i = 0; i < all; i++)
        if (!ok(LW(list + i * 4), 128)) return false;
    RoofProbe &g = g_probe;
    g.list = list, g.all = all, g.ground = ground, g.walls = walls, g.over = over;
    g.carx = carpos[0], g.cary = carpos[1], g.carz = carpos[2];
    memcpy(g.box, host(topo), 16);
    g.valid = true;
    // the car's axes across the ground
    double ax[2] = {pose[0], pose[1]}, ay[2] = {pose[4], pose[5]};
    for (double *a : {ax, ay}) {
        const double l = sqrt(a[0] * a[0] + a[1] * a[1]);
        if (l > 1e-3) a[0] /= l, a[1] /= l;
        else a[0] = 0, a[1] = 0;
    }
    const double off[5][2] = {{0, 0}, {2, 0}, {-2, 0}, {0, 2}, {0, -2}};
    int roofed = 0, hidden = 0, places = 0;
    for (const auto &o : off) {
        const double x = carpos[0] + ax[0] * o[0] + ay[0] * o[1], y = carpos[1] + ax[1] * o[0] + ay[1] * o[1];
        double floor;
        if (!g.floor_at(x, y, floor)) continue;         // no ground known here
        places++;
        roofed += g.roof_at(x, y, floor, true) > 0;
        if (sun) hidden += g.sun_hidden(x, y, floor, sun);
    }
    if (!places) return false;
    roofed_part = (float)roofed / places, hidden_part = (float)hidden / places;
    return true;
}

// How much the car is under a roof (`lamps`, for the lamps' shadows) and out of the sun (the return, for the sun's), both 0..1.
// `known`: its ground was found (else the lamps' shadows stay as they were).
static float lamps_tunnel(Ctx &c, u32 info, const float pose[16], const double away[3], float &lamps, bool &known)
{
    known = false;
    lamps = 0.0f;
    g_probe.valid = false;
    if (!lamps_on()) return 0.0f;
    const double sun[3] = {-away[0], -away[1], -away[2]};
    float now_lamps, now_sun;
    if (!roof_probe(c, info, pose, sun, now_lamps, now_sun)) return 0.0f;
    known = true;
    // eased by the car
    auto it = g_roof_eased.find(info);
    if (it == g_roof_eased.end() || g_frame_no - it->second.frame > 30) {
        g_roof_eased[info] = {now_lamps, now_sun, g_frame_no};
    } else if (g_frame_no != it->second.frame) {
        const float k = 1.0f - powf(1.0f - (float)kRoofEase, (float)(g_frame_no - it->second.frame));
        it->second.lamps += (now_lamps - it->second.lamps) * k;
        it->second.sun += (now_sun - it->second.sun) * k;
        it->second.frame = g_frame_no;
        now_lamps = it->second.lamps, now_sun = it->second.sun;
    } else {
        now_lamps = it->second.lamps, now_sun = it->second.sun;
    }
    if (g_frame_no % 600 == 0)
        for (auto e = g_roof_eased.begin(); e != g_roof_eased.end();)
            e = g_frame_no - e->second.frame > 300 ? g_roof_eased.erase(e) : std::next(e);
    lamps = now_lamps;
    return now_sun;
}

// Where a lamp's shadow comes out from under the roof (the user, 2026-11-25: the lamps' shadows are not to stick out of the
// tunnel; out there the day outshines a lamp a hundred times and more). It ends at the roof's edge: a wall standing up from the
// ground across the way from the lamp through the car, at the first place on that way that has no roof (native_shadow.frag fades
// it out over 0.3 metres either side). Only the ceilings and the ground count here, not the lamps standing in for one, and only
// when the car's own place has a roof: else there is no edge to go by. The car's polygons reach some 8 metres about it; an edge
// further than that is not found, and the shadow is as before.
static bool lamp_cut(const double mid[3], const double from[3], double plane[4])
{
    double d[2] = {mid[0] - from[0], mid[1] - from[1]};
    const double l = sqrt(d[0] * d[0] + d[1] * d[1]);
    double floor;
    if (l < 0.5 || !g_probe.floor_at(mid[0], mid[1], floor) || !(g_probe.roof_at(mid[0], mid[1], floor, false) > 0)) return false;
    d[0] /= l, d[1] /= l;
    // -1: no ground known; 0: open; 1: a roof
    const auto test = [&](double t) {
        const double x = mid[0] + d[0] * t, y = mid[1] + d[1] * t;
        double f;
        if (!g_probe.floor_at(x, y, f)) return -1;
        return g_probe.roof_at(x, y, f, false) > 0 ? 1 : 0;
    };
    double roof = 0, open = -1;
    for (double t = 1.0; t <= 14.0; t += 1.0) {
        const int r = test(t);
        if (r == 0) {
            open = t;
            break;
        }
        if (r == 1) roof = t;
    }
    if (open < 0) return false;
    for (int i = 0; i < 4; i++) {                       // the edge to a quarter of a metre
        const double t = 0.5 * (roof + open);
        if (test(t) == 0) open = t;
        else roof = t;
    }
    const double t = 0.5 * (roof + open);
    plane[0] = d[0], plane[1] = d[1], plane[2] = 0;
    plane[3] = d[0] * (mid[0] + d[0] * t) + d[1] * (mid[1] + d[1] * t);
    return true;
}

// The car's lamps (kLampsPerCar at most) and each one's cell: how the lamp sees the ball that holds the car; and the block of the
// frame's lights the shader reads them from (native_shadow.frag, lamps). The block, two NativeLights from s.block on, in quads:
//   0      the count of lamps, the light off the walls (kLampAmbient), how much the car is under a roof, 0
//   1 + 8 i, lamp i:  +0..+3 the world to its cell (u, v 0..1 over w, the third K (z - n) over w = z: the columns)
//                     +4 its cell's number among the lamps' (native_vk.cpp), K, n, the tangent of the cell's half-width
//                     +5 its width (the soft edge), where its shadow has faded out (metres along its ray), how much of it there
//                        is (its scale, below), 0
//                     +6 where it is, 0;  +7 where its shadow ends, the roof's edge (lamp_cut): a x + b y + c z <= d, or
//                        0, 0, 0, 1 for nowhere
static void lamps_pick(Ctx &c, ShadowCar &s, int index)
{
    s.lamps = 0;
    s.block = -1;
    if (!lamps_on() || s.cell < 0 || index >= kLampCells / kLampsPerCar) return;
    lamps_read(c.r[28].w[0]);
    if (g_sources.empty()) return;
    // only under a roof (the user, 2026-11-25: the lamps' shadows are not to come out of the tunnel; a car on the road over a tunnel
    // has its lamps below it and no roof); a car whose ground is not known keeps them
    const double roofed = s.roof_known ? s.roofed : 1.0;
    if (!(roofed > 0.01)) return;
    const double mid[3] = {s.pose[12], s.pose[13], s.pose[14] + 0.5};
    // the ones that give the car the most light where it is, and one more
    int top[kLampsPerCar + 1];
    double light[kLampsPerCar + 1];
    for (int k = 0; k <= kLampsPerCar; k++) top[k] = -1, light[k] = 0;
    for (size_t i = 0; i < g_sources.size(); i++) {
        const double *at = g_sources[i].at;
        const double dx = mid[0] - at[0], dy = mid[1] - at[1], dz = mid[2] - at[2];
        const double d2 = dx * dx + dy * dy + dz * dz;
        if (!(d2 < kLampFar * kLampFar)) continue;
        const double t = std::min(std::max((sqrt(d2) - kLampNear) / (kLampFar - kLampNear), 0.0), 1.0);
        const double l = (1.0 - t * t * (3.0 - 2.0 * t)) / std::max(d2, 9.0);
        for (int k = 0; k <= kLampsPerCar; k++) {
            if (l <= light[k]) continue;
            for (int j = kLampsPerCar; j > k; j--) light[j] = light[j - 1], top[j] = top[j - 1];
            light[k] = l, top[k] = (int)i;
            break;
        }
    }
    for (int k = 0; k < kLampsPerCar; k++) {
        if (top[k] < 0 || !(light[k] > 0)) continue;
        // A lamp is in the set while it is among the nearest, and goes as the next one comes in: so much of it is there as its
        // light here is more than the one left out's. At the swap it is none, so its shadow is gone before it is dropped
        double scale = (light[k] - light[kLampsPerCar]) / light[k];
        const double *from = g_sources[top[k]].at;
        double f[3] = {mid[0] - from[0], mid[1] - from[1], mid[2] - from[2]};
        const double dist = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]), rs = s.radius;
        if (!(dist > rs * 1.15) || !(dist < 200.0)) continue;      // the lamp all but in the car: no shadow that means anything
        // and fading in from there, so the shadow does not jump in or out as the lamp comes that near
        const double near = std::min((dist - rs * 1.15) / (rs * 0.25), 1.0);
        scale *= near * near * (3.0 - 2.0 * near);
        if (!(scale > 0.02)) continue;
        for (double &v : f) v /= dist;
        double r[3] = {f[1], -f[0], 0};                         // across the ray, level
        double rl = sqrt(r[0] * r[0] + r[1] * r[1]);
        if (rl < 1e-3) r[0] = 1, r[1] = 0, rl = 1;
        r[0] /= rl, r[1] /= rl;
        const double up[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
        ShadowCar::Lamp &L = s.lamp[s.lamps];
        L.tn = rs / sqrt(dist * dist - rs * rs);
        L.n = dist - rs;
        const double far = dist + rs;
        L.k = far / (far - L.n);
        L.fade = far + kLampFade;
        L.scale = scale;
        L.size = g_sources[top[k]].size;
        for (int j = 0; j < 3; j++) L.at[j] = from[j];
        L.cut[0] = L.cut[1] = L.cut[2] = 0, L.cut[3] = 1;
        if (!lamp_cut(mid, from, L.cut)) L.cut[0] = L.cut[1] = L.cut[2] = 0, L.cut[3] = 1;
        L.cell = index * kLampsPerCar + s.lamps;
        const double sr = r[0] * from[0] + r[1] * from[1] + r[2] * from[2];
        const double su = up[0] * from[0] + up[1] * from[1] + up[2] * from[2];
        const double sf = f[0] * from[0] + f[1] * from[1] + f[2] * from[2];
        double *m = L.clip;
        for (int j = 0; j < 3; j++) {
            m[j * 4 + 0] = r[j] / L.tn;
            m[j * 4 + 1] = up[j] / L.tn;
            m[j * 4 + 2] = L.k * f[j];
            m[j * 4 + 3] = f[j];
        }
        m[12] = -sr / L.tn;
        m[13] = -su / L.tn;
        m[14] = L.k * (-sf - L.n);
        m[15] = -sf;
        s.lamps++;
    }
    if (!s.lamps) return;
    // the block
    const size_t first = g_frame.lights.size();
    g_frame.lights.resize(first + 2);
    float *q = &g_frame.lights[first].q[0][0];
    memset(q, 0, 2 * sizeof(NativeLight));
    q[0] = (float)s.lamps, q[1] = (float)kLampAmbient, q[2] = (float)roofed;
    for (int i = 0; i < s.lamps; i++) {
        const ShadowCar::Lamp &L = s.lamp[i];
        float *o = q + 4 * (1 + 8 * i);
        for (int k = 0; k < 4; k++) {               // the column k of the world to the cell
            o[k * 4 + 0] = (float)(0.5 * L.clip[k * 4 + 0] + 0.5 * L.clip[k * 4 + 3]);
            o[k * 4 + 1] = (float)(0.5 * L.clip[k * 4 + 1] + 0.5 * L.clip[k * 4 + 3]);
            o[k * 4 + 2] = (float)L.clip[k * 4 + 2];
            o[k * 4 + 3] = (float)L.clip[k * 4 + 3];
        }
        o[16] = (float)L.cell, o[17] = (float)L.k, o[18] = (float)L.n, o[19] = (float)L.tn;
        o[20] = (float)L.size, o[21] = (float)L.fade, o[22] = (float)L.scale;
        o[24] = (float)L.at[0], o[25] = (float)L.at[1], o[26] = (float)L.at[2];
        for (int k = 0; k < 4; k++) o[28 + k] = (float)L.cut[k];
    }
    s.block = (int)first;
}

// CarRenderInfo::Render has run for a view (mid_car_end): the car's place among this frame's, and the sun's ray for it
static int shadow_car(Ctx &c, u32 info, const float pose[16], bool moves, const float move[16])
{
    for (size_t i = 0; i < g_shadow_cars.size(); i++)
        if (g_shadow_cars[i].info == info) return (int)i;
    if (g_shadow_cars.size() >= 64) return -1;
    ShadowCar s = {};
    s.info = info;
    memcpy(s.pose, pose, sizeof s.pose);
    s.cell = (int)g_shadow_cars.size() < kShadowCells ? (int)g_shadow_cars.size() : -1;
    s.strength = -1;
    for (int &p : s.patch) p = -1;
    s.moves = moves;
    if (moves) memcpy(s.move, move, sizeof s.move);
    // the ray: the game's own (0x120d60 takes the car's place, leaves the place less the sun's at 0x332920, never steeper... than
    // 4600 of 65536 of a turn above the ground). Its argument goes below the stack, where pc_call's own frame does not reach
    const u32 at = (c.r[29].w[0] - 0x100) & ~15u;
    float place[4] = {pose[12], pose[13], pose[14], 1.0f};
    memcpy(host(at), place, 16);
    g_pc_ctx = &c;
    pc_call(0x120d60, at);
    float ray[3];
    memcpy(ray, host(0x332920), 12);
    double l[3] = {ray[0], ray[1], ray[2]};
    double len = sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
    if (!(len > 1e-6) || !(len < 1e12)) l[0] = 0.5, l[1] = 0, l[2] = -1, len = sqrt(1.25);
    for (double &v : l) v /= len;
    if (l[2] > 0) l[0] = -l[0], l[1] = -l[1], l[2] = -l[2];             // away from the sun is down
    // across the ray: right is level, up is the third
    double right[3] = {-l[1], l[0], 0};                                 // the ray by the world's up
    double rl = sqrt(right[0] * right[0] + right[1] * right[1]);
    if (rl < 1e-6) right[0] = 1, right[1] = 0, rl = 1;
    right[0] /= rl, right[1] /= rl;
    const double up[3] = {right[1] * l[2] - right[2] * l[1], right[2] * l[0] - right[0] * l[2], right[0] * l[1] - right[1] * l[0]};
    const double mid[3] = {pose[12], pose[13], pose[14] + 0.5};
    // The cell's size by the car's own: the points of its collision box, which the game's own shadow is made of (Render, 0x121e30
    // on: the Car is the CarRenderInfo's first word, its body at +52, the body's box at +8; the box has its count of points at +16
    // and the points at +32, 20 bytes each with x, y, z at +4 in the car's own space). Never smaller than it was for every car.
    double reach = kShadowReach, deep = kShadowDeep;
    double car_across = 2.5, car_tall = 1.0;        // a car's, when its box cannot be read
    s.bottom = pose[14] - 0.6;
    s.lo[0] = -1.2f, s.lo[1] = -2.6f, s.lo[2] = -0.1f, s.hi[0] = 1.2f, s.hi[1] = 2.6f, s.hi[2] = 1.5f;     // (a car's, likewise)
    {
        const auto in_game = [](u32 a) { return a >= 0x100000 && a < 0x2000000 - 64 && !(a & 3); };
        const u32 car = in_game(info) ? LW(info) : 0, body = in_game(car) ? LW(car + 52) : 0, box = in_game(body) ? LW(body + 8) : 0;
        const s32 count = in_game(box) ? (s16)LH(box + 16) : 0;
        const u32 points = in_game(box) ? LW(box + 32) : 0;
        if (count >= 4 && count <= 64 && in_game(points) && in_game(points + (u32)count * 20)) {
            double across = 0, tall = 0, lowest = 1e30;
            bool sane = true;
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            for (s32 i = 0; i < count; i++) {
                float at[3];
                memcpy(at, host(points + (u32)i * 20 + 4), 12);
                if (!(fabsf(at[0]) < 40.0f && fabsf(at[1]) < 40.0f && fabsf(at[2]) < 40.0f)) sane = false;
                across = std::max(across, sqrt((double)at[0] * at[0] + (double)at[1] * at[1]));
                tall = std::max(tall, fabs((double)at[2] - 0.5));
                lowest = std::min(lowest, (double)pose[2] * at[0] + (double)pose[6] * at[1] + (double)pose[10] * at[2] + pose[14]);
                for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], at[k]), hi[k] = std::max(hi[k], at[k]);
            }
            if (sane) {
                car_across = across, car_tall = tall;
                s.bottom = lowest;
                memcpy(s.lo, lo, sizeof lo), memcpy(s.hi, hi, sizeof hi);
                reach = std::min(std::max(reach, across + tall + 0.3), 16.0);
                deep = std::min(std::max(deep, sqrt(across * across + tall * tall) + 1.2), 18.0);
            }
        }
    }
    s.reach = reach, s.deep = deep;
    s.radius = std::min(sqrt(car_across * car_across + car_tall * car_tall) + 0.3, 12.0);
    double *m = s.light;
    for (int k = 0; k < 3; k++) {
        m[k * 4 + 0] = right[k] / reach;
        m[k * 4 + 1] = up[k] / reach;
        m[k * 4 + 2] = l[k] / (2 * deep);
        m[k * 4 + 3] = 0;
    }
    m[12] = -(mid[0] * right[0] + mid[1] * right[1] + mid[2] * right[2]) / reach;
    m[13] = -(mid[0] * up[0] + mid[1] * up[1] + mid[2] * up[2]) / reach;
    m[14] = (-(mid[0] * l[0] + mid[1] * l[1] + mid[2] * l[2]) + deep) / (2 * deep);
    m[15] = 1;
    s.tunnel = lamps_tunnel(c, info, pose, l, s.roofed, s.roof_known);
    lamps_pick(c, s, (int)g_shadow_cars.size());
    g_shadow_cars.push_back(s);
    return (int)g_shadow_cars.size() - 1;
}

// A shadow's matrices: `space` takes the world to the shadow's own (u, v, the third), and the picture's (x, y, depth, 1) goes to
// the world by the view's matrix inverted. For the picture between two frames the view is the one halfway and the car is where it
// was halfway (as its draws are: the mean of the matrices).
static bool shadow_matrices(NativeShadow &out, const ShadowCar &s, const double space[16], u32 id, ShadowFrom &from)
{
    const int half_w = LW(g_target + 0x1c) / 2, half_h = LW(g_target + 0x20) / 2;
    const float z_scale = depth_scale(g_target);
    if (half_w <= 0 || half_h <= 0) return false;
    clip_now();
    double view[16], back[16], to[16], space_back[16];
    clip_matrix_d(view, g_now_p, g_now_q, nullptr, half_w, half_h, z_scale);
    if (!invert4d(view, back) || !invert4d(space, space_back)) return false;
    mul_d(to, space, back);
    for (int i = 0; i < 16; i++) out.to[i] = (float)to[i];
    mul_d(from.now, view, space_back);
    from.has_mid = false;
    out.has_mid = false;
    // how large the car is in the view: its length over the view's width, where it stands
    const double w = view[3] * s.pose[12] + view[7] * s.pose[13] + view[11] * s.pose[14] + view[15];
    const double across = sqrt(view[0] * view[0] + view[4] * view[4] + view[8] * view[8]);
    out.size = w > 1e-6 ? (float)(4.5 * across / w * 0.5) : 1.0f;
    out.view[0] = (float)(s32)LW(g_target + 0x14), out.view[1] = (float)(s32)LW(g_target + 0x18);
    out.view[2] = (float)(s32)LW(g_target + 0x1c), out.view[3] = (float)(s32)LW(g_target + 0x20);
    out.target = (u8)id;
    if (!g_double_now) return true;
    u32 pack = 0;
    for (const auto &v : g_view_pack)
        if (v.target == g_target_ptr) pack = v.pack;
    const PackSeen *seen = pack ? pack_seen_known(id, pack) : nullptr;
    if (!seen || !seen->has_prev) return true;
    double before[16], halfway[16], car[16], car_back[16], t1[16];
    clip_matrix_d(before, seen->prev_p, seen->prev_q, nullptr, half_w, half_h, z_scale);
    for (int i = 0; i < 16; i++) halfway[i] = 0.5 * (before[i] + view[i]);
    if (!invert4d(halfway, back)) return true;
    for (int i = 0; i < 16; i++) car[i] = (i % 5 == 0 ? 0.5 : 0.0) + (s.moves ? 0.5 * s.move[i] : (i % 5 == 0 ? 0.5 : 0.0));
    if (!invert4d(car, car_back)) return true;
    mul_d(t1, space, car_back);
    mul_d(to, t1, back);
    for (int i = 0; i < 16; i++) out.to_mid[i] = (float)to[i];
    out.has_mid = true;
    mul_d(t1, halfway, car);
    mul_d(from.mid, t1, space_back);
    from.has_mid = true;
    return true;
}

// the players' views: the shadows go over the picture here, at the first of the game's own
static void shadow_fx(u32 id)
{
    // The mirror: where its first shadow polygon stood among its draws. Its shadows went over all the rest of it, the smoke and
    // the sparks too (the user, 2026-11-17: the shadow shows above the effects in the mirror, which makes no sense); now they go
    // where the game's own lie, under what is transparent and comes after (native_vk.cpp, draw_env_views).
    if (id == 7 && g_shadow_rvm_at == ~0u) g_shadow_rvm_at = (u32)g_frame.draws.size();
    if (id > 2 || g_shadow_fx[id]) return;
    g_shadow_fx[id] = true;
    NativeFx &f = add_fx(FX_SHADOW, g_target);
    f.target = (u8)id;
}

// this view's shadow of the car from the sun, once
static void shadow_sun(ShadowCar &s, u32 id)
{
    if ((s.made >> id) & 1 || s.cell < 0 || s.strength < 0) return;
    s.made |= 1u << id;
    if (s.strength <= 0) return;
    double space[16];
    for (int k = 0; k < 4; k++) {
        space[k * 4 + 0] = 0.5 * s.light[k * 4 + 0] + 0.5 * s.light[k * 4 + 3];
        space[k * 4 + 1] = 0.5 * s.light[k * 4 + 1] + 0.5 * s.light[k * 4 + 3];
        space[k * 4 + 2] = s.light[k * 4 + 2];
        space[k * 4 + 3] = s.light[k * 4 + 3];
    }
    NativeShadow n = {};
    n.kind = 1;
    n.cell = (u16)s.cell;
    n.colour[3] = s.strength;
    const double softer = std::min(std::max(g_cfg.shadow_softness, 25), 200) * 0.01;
    n.soft = (float)(kShadowSoftMost * softer / (2.0 * s.reach));
    n.low = (float)(kShadowSoftLeast / (2.0 * s.reach));
    n.high = (float)(kShadowSoftRise * softer * s.deep / s.reach);      // a metre along the ray is 1 / (2 deep) of the third
    n.metres[0] = (float)(2.0 * s.reach), n.metres[1] = (float)(2.0 * s.deep);   // the cell in metres (native_shadow.frag: what faces the sun)
    n.dbg_car = (u16)(&s - g_shadow_cars.data() + 1);
    {   // the world's height in the shadow's own space, less the car's lowest point
        double back[16];
        if (invert4d(space, back)) n.dbg_row[0] = (float)back[2], n.dbg_row[1] = (float)back[6], n.dbg_row[2] = (float)back[10],
                                   n.dbg_row[3] = (float)(back[14] - s.bottom);
    }
    // (the new renderer, 2026-12-16) the cell's space, and the car's outline as the sun sees it: its box's corners in the cell's x, y,
    // half a metre more each way (what the box leaves out: mirrors, a wing)
    for (int i = 0; i < 16; i++) n.space[i] = (float)space[i];
    n.foot[0] = n.foot[1] = 1e30f, n.foot[2] = n.foot[3] = -1e30f;
    for (int c = 0; c < 8; c++) {
        const double at[3] = {(c & 1) ? s.hi[0] : s.lo[0], (c & 2) ? s.hi[1] : s.lo[1], (c & 4) ? s.hi[2] : s.lo[2]};
        double w[3];
        for (int k = 0; k < 3; k++) w[k] = s.pose[k] * at[0] + s.pose[4 + k] * at[1] + s.pose[8 + k] * at[2] + s.pose[12 + k];
        for (int r = 0; r < 2; r++) {
            const double v = space[r] * w[0] + space[4 + r] * w[1] + space[8 + r] * w[2] + space[12 + r];
            n.foot[r] = std::min(n.foot[r], (float)v), n.foot[2 + r] = std::max(n.foot[2 + r], (float)v);
        }
    }
    const float more = (float)(0.5 / (2.0 * s.reach));
    n.foot[0] -= more, n.foot[1] -= more, n.foot[2] += more, n.foot[3] += more;
    ShadowFrom from;
    if (!shadow_matrices(n, s, space, id, from)) {
        s.made &= ~(1u << id);
        return;
    }
    g_frame.shadows.push_back(n);
    g_shadow_from.push_back(from);
}

static int shadow_reach(const double now[16], const double *mid, double z0, double z1, double box[4], const double *uv = nullptr);

// this view's shadow of the car's tunnel lamps, once: the players' views and the mirror. Its `to` takes the picture to the world;
// where it can fall is worked out here: the car and kLampFade metres about it, from 3 metres under it to 4 over
static void shadow_lamps(ShadowCar &s, u32 id)
{
    if (s.block < 0 || (id != 1 && id != 2 && id != 7) || (s.lamp_made >> id) & 1) return;
    s.lamp_made |= 1u << id;
    static const double identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    NativeShadow n = {};
    n.kind = 3;
    n.block = (u32)s.block * 22;
    n.dbg_car = (u16)(&s - g_shadow_cars.data() + 1);
    n.dbg_row[2] = 1.0f, n.dbg_row[3] = (float)-s.bottom;          // its own space is the world
    ShadowFrom from;
    if (!shadow_matrices(n, s, identity, id, from)) return;
    const double r = s.radius + kLampFade, lo[3] = {s.pose[12] - r, s.pose[13] - r, s.pose[14] - 3.0};
    double cube[16] = {2 * r, 0, 0, 0, 0, 2 * r, 0, 0, 0, 0, 7.0, 0, lo[0], lo[1], lo[2], 1};       // the unit cube to that box
    double now_m[16], mid_m[16], now[4];
    n.box[0] = n.box[1] = -1, n.box[2] = n.box[3] = 1;
    mul_d(now_m, from.now, cube);
    if (from.has_mid) mul_d(mid_m, from.mid, cube);
    const int seen = shadow_reach(now_m, from.has_mid ? mid_m : nullptr, 0.0, 1.0, now);
    if (seen == 0) {                        // none of it on the picture (shadow_reach)
        n.box[0] = n.box[1] = 1, n.box[2] = n.box[3] = -1;
    } else if (seen > 0) {
        const double mx = 0.02 + 0.05 * (now[2] - now[0]), my = 0.02 + 0.05 * (now[3] - now[1]);
        n.box[0] = (float)std::max(now[0] - mx, -1.0), n.box[1] = (float)std::max(now[1] - my, -1.0);
        n.box[2] = (float)std::min(now[2] + mx, 1.0), n.box[3] = (float)std::min(now[3] + my, 1.0);
    }
    g_frame.shadows.push_back(n);
    g_shadow_from.push_back(from);
}

// a draw has just been made (add_strip): a car's opaque one goes into the car's cell of the map, and the car's shadow from the sun
// into this view
static void shadow_caster()
{
    if (!g_owner || g_owner->car < 0 || g_node_poly || (size_t)g_owner->car >= g_shadow_cars.size()) return;
    const u32 id = g_draw_target;
    if (id != 1 && id != 2 && id != 7) return;
    ShadowCar &s = g_shadow_cars[g_owner->car];
    if (s.strength < 0 && g_light_ctx) {            // the car's light context +212: the sunlight where it is (0x121fd8 on)
        float sunlight;
        memcpy(&sunlight, host(g_light_ctx + 212), 4);
        const float amount = !(sunlight >= 0.4f) ? 0.0f : sunlight <= 1.0f ? (sunlight - 0.4f) / 0.6f : 1.0f;
        s.strength = 90.0f * amount / 128.0f * (1.0f - s.tunnel);     // none in a tunnel (Very High: lamps_tunnel)
    }
    if (!(id == 7 && shadows_mirror_ps2())) {
        shadow_sun(s, id);
        shadow_lamps(s, id);
    }
    const NativeDraw &d = g_frame.draws.back();
    // Glass (2026-11-17, the user: the shadow could take the light through the glass into account). What blends over the picture
    // by its alpha is the car's glass: it casts too, into a half of the map of its own, and where a ray meets nothing of the car
    // but glass the ground has a faint shadow, the glass's tint (native_shadow.frag). Where a ray meets the body as well, the
    // body's shadow is all there is, as before.
    const bool glass = d.blend == NB_ALPHA;
    if (s.cell < 0 || (d.blend != NB_OPAQUE && !glass)) return;
    g_caster_of.push_back({(u16)g_owner->car, (u8)id});      // (the draw has no vertices yet: counted at the frame's end)
    NativeShadowCaster k = {};
    k.draw = (u32)g_frame.draws.size() - 1;
    k.cell = (u16)s.cell;
    k.glass = glass ? 1 : 0;
    double local[16], clip[16];
    for (int i = 0; i < 16; i++) local[i] = g_now_l[i];
    mul_d(clip, s.light, local);
    for (int i = 0; i < 16; i++) k.clip[i] = (float)clip[i];
    g_frame.casters.push_back(k);
    // and into the cells of its lamps (the body alone: no glass in them)
    if (glass) return;
    for (int i = 0; i < s.lamps; i++) {
        g_caster_of.push_back({(u16)g_owner->car, (u8)id});
        NativeShadowCaster q = {};
        q.draw = k.draw;
        q.cell = (u16)(kShadowCells + s.lamp[i].cell);
        q.glass = 0;
        mul_d(clip, s.lamp[i].clip, local);
        for (int j = 0; j < 16; j++) q.clip[j] = (float)clip[j];
        g_frame.casters.push_back(q);
    }
}

// (stage 8) a bin of cars' parts drawn by the card has just been read (obj_marker): each job's car gets its shadows in this view as
// shadow_caster gives a car's draw them (the sun's, its tunnel lamps'), and the job casts into the car's cell of the map: its part
// whole (its job's pieces of the registry, no vertices of the frame's own), the bin's draw's texture for the alpha test
static void obj_car_casters(const NativeObjBin &bin, u32 draw_at)
{
    const u32 id = g_draw_target;
    if ((id != 1 && id != 2 && id != 7) || draw_at >= g_frame.draws.size()) return;
    for (u32 j = bin.first; j != UINT32_MAX; j = g_frame.obj_jobs[j].next) {
        const u32 from = car_job_from(j);
        const MidOwner *o = from ? mid_owner_of(from) : nullptr;
        if (!o || o->car < 0 || (size_t)o->car >= g_shadow_cars.size()) continue;
        const NativeObjJob &job = g_frame.obj_jobs[j];
        ShadowCar &s = g_shadow_cars[o->car];
        if (s.strength < 0 && job.ctx) {    // the car's light context +212: the sunlight where it is (shadow_caster's)
            float sunlight;
            memcpy(&sunlight, host(job.ctx + 212), 4);
            const float amount = !(sunlight >= 0.4f) ? 0.0f : sunlight <= 1.0f ? (sunlight - 0.4f) / 0.6f : 1.0f;
            s.strength = 90.0f * amount / 128.0f * (1.0f - s.tunnel);
        }
        if (!(id == 7 && shadows_mirror_ps2())) {
            shadow_sun(s, id);
            shadow_lamps(s, id);
        }
        const NativeDraw &d = g_frame.draws[draw_at];
        const bool glass = d.blend == NB_ALPHA;
        if (s.cell < 0 || (d.blend != NB_OPAQUE && !glass)) continue;
        if (!job.local || job.local > g_frame.locals.size() || !job.n || (size_t)job.strip0 + job.n > g_obj_piece_rng.size()) continue;
        NativeShadowCaster k = {};
        k.draw = draw_at;
        k.cell = (u16)s.cell;
        k.glass = glass ? 1 : 0;
        k.first = (u32)g_frame.ranges.size();
        NativeRange *r = g_frame.ranges.grow(job.n);
        for (u32 i = 0; i < job.n; i++) r[i] = g_obj_piece_rng[job.strip0 + i], k.verts += r[i].count;
        k.ranges = job.n;
        double local[16], clip[16];
        for (int i = 0; i < 16; i++) local[i] = g_frame.locals[job.local - 1].m[i];
        mul_d(clip, s.light, local);
        for (int i = 0; i < 16; i++) k.clip[i] = (float)clip[i];
        g_caster_of.push_back({(u16)o->car, (u8)id});
        g_frame.casters.push_back(k);
        if (glass) continue;                // (the lamps' cells: the body alone)
        for (int i = 0; i < s.lamps; i++) {
            g_caster_of.push_back({(u16)o->car, (u8)id});
            NativeShadowCaster q = k;
            q.cell = (u16)(kShadowCells + s.lamp[i].cell);
            mul_d(clip, s.lamp[i].clip, local);
            for (int c = 0; c < 16; c++) q.clip[c] = (float)clip[c];
            g_frame.casters.push_back(q);
        }
    }
}

// A test on the user's word (2026-11-26: "take away the static shadow's texture, to see what is there" under the car, with the
// Ambient Occlusion on): the patch under a car (<car>_SHADOWIG) is left out of the race's views at every Shadows level, neither the
// game's polygon nor the port's own. The sun's shadow stays. Back to false when the user says so (he did, the same day: the patch is
// back; AO had given no shade under the car, so it was taken off round the cars and kept on their bodies, ПОРА111).
static const bool kNoPatchTest = false;

// A POLY3D node of the lists: one of a car's two shadows? True: the port draws it its own way, the polygon is left out. node 0:
// the one strip one_data / one_qwords
static bool shadow_poly(u32 node, u32 one_data, u32 one_qwords)
{
    if (kNoPatchTest && g_texture && g_target && pc_racing()) {
        const u32 view = LW(g_target);
        const char *name = (const char *)host(g_texture + 8);
        const size_t len = strnlen(name, 40);
        if ((view == 1 || view == 2 || view == 7) && len > 9 && len < 40 && !strcmp(name + len - 9, "_SHADOWIG")) return true;
    }
    if (!shadows_level() || !g_texture || !g_target || !g_pack || !g_owner || g_owner->car < 0 || (size_t)g_owner->car >= g_shadow_cars.size()) return false;
    const u32 id = LW(g_target);
    if (id != 1 && id != 2 && id != 7) return false;
    if (id == 7 && shadows_mirror_ps2()) return false;     // Optimized: the mirror's the game's own
    const char *name = (const char *)host(g_texture + 8);
    const size_t len = strnlen(name, 40);
    const bool ramp = !strcmp(name, "SHADOWRAMP");
    const bool patch = len > 9 && len < 40 && !strcmp(name + len - 9, "_SHADOWIG");
    if (!ramp && !patch) return false;
    ShadowCar &s = g_shadow_cars[g_owner->car];
    if (ramp) {
        if (!((s.made >> id) & 1)) return false;    // no outline of this car in this view: the game's own
        shadow_fx(id);
        return true;
    }
    // the patch: the polygon's corners say where the texture lies on the ground (u and v go straight with x and y) and how high
    float xs[64], ys[64], zs[64], us[64], vs[64];
    u32 n = 0, rgba = 0x80808080;
    const u32 strips = node ? LH(node + 8) : 1;
    for (u32 i = 0; i < strips && n < 64; i++) {
        static thread_local u32 vu[VU_QUADS][4];
        memset(vu, 0, sizeof vu);
        if (!unpack_strip(node ? LW(node + 12 + i * 8) : one_data, node ? LH(node + 10 + i * 8) : one_qwords, vu)) continue;
        const u32 count = vu[0][0] & 0xff;
        if (count < 3 || count > 30) continue;
        if (!n) rgba = (vu[52][0] & 255) | (vu[52][1] & 255) << 8 | (vu[52][2] & 255) << 16 | (vu[52][3] & 255) << 24;
        for (u32 v = 0; v < count && n < 64; v++, n++) {
            const u32 g = 2 + 3 * (v / 4), l = v % 4;
            memcpy(&xs[n], &vu[g][l], 4);
            memcpy(&ys[n], &vu[g + 1][l], 4);
            memcpy(&zs[n], &vu[g + 2][l], 4);
            memcpy(&us[n], &vu[32 + (v >> 1)][v & 1 ? 3 : 0], 4);
            memcpy(&vs[n], &vu[32 + (v >> 1)][v & 1 ? 2 : 1], 4);
        }
    }
    if (n < 3) return false;
    // More of the same patch (its grid comes as several polygons), or its first. The heights are taken from the plane through all
    // the corners read so far, not from a level (2026-11-17): by a level the patch of a car on a slope was a slab as thick as
    // the slope under the car is high, and lay on the car's own sills and bumper at its lower end. The plane is fitted over the
    // whole grid, since each corner was dropped onto the terrain by itself and one on a kerb would tilt a plane through three.
    const bool more = s.patch[id] >= 0 && (size_t)s.patch[id] < g_frame.shadows.size() && g_shadow_from.size() == g_frame.shadows.size();
    if (more && g_patch.shadow != s.patch[id]) {    // not the one being read: it stays as it is
        shadow_fx(id);
        return true;
    }
    if (!more) {
        // where the texture lies on the ground: u and v go straight with x and y. Three corners not in a line: the first, the
        // furthest from it, the furthest from the line through those two
        u32 b = 1, c3 = 2;
        double far = -1;
        for (u32 i = 1; i < n; i++) {
            const double dx = xs[i] - xs[0], dy = ys[i] - ys[0];
            if (dx * dx + dy * dy > far) far = dx * dx + dy * dy, b = i;
        }
        far = -1;
        for (u32 i = 1; i < n; i++) {
            const double cross = fabs((double)(xs[b] - xs[0]) * (ys[i] - ys[0]) - (double)(xs[i] - xs[0]) * (ys[b] - ys[0]));
            if (cross > far) far = cross, c3 = i;
        }
        const double x1 = xs[b] - xs[0], y1 = ys[b] - ys[0], x2 = xs[c3] - xs[0], y2 = ys[c3] - ys[0];
        const double det = x1 * y2 - x2 * y1;
        if (fabs(det) < 1e-4) return false;
        const double ua = ((us[b] - us[0]) * y2 - (us[c3] - us[0]) * y1) / det, ub = (x1 * (us[c3] - us[0]) - x2 * (us[b] - us[0])) / det;
        const double va = ((vs[b] - vs[0]) * y2 - (vs[c3] - vs[0]) * y1) / det, vb = (x1 * (vs[c3] - vs[0]) - x2 * (vs[b] - vs[0])) / det;
        g_patch.shadow = -1;
        g_patch.n = 0;
        g_patch.map[0] = ua, g_patch.map[1] = ub, g_patch.map[2] = us[0] - ua * xs[0] - ub * ys[0];
        g_patch.map[3] = va, g_patch.map[4] = vb, g_patch.map[5] = vs[0] - va * xs[0] - vb * ys[0];
    }
    for (u32 i = 0; i < n && g_patch.n < 256; i++, g_patch.n++)
        g_patch.x[g_patch.n] = xs[i], g_patch.y[g_patch.n] = ys[i], g_patch.z[g_patch.n] = zs[i];
    // the plane: z = cz + pa (x - cx) + pb (y - cy), by least squares about the corners' middle
    const u32 all = g_patch.n;
    double cx = 0, cy = 0, cz = 0;
    for (u32 i = 0; i < all; i++) cx += g_patch.x[i], cy += g_patch.y[i], cz += g_patch.z[i];
    cx /= all, cy /= all, cz /= all;
    double sxx = 0, sxy = 0, syy = 0, sxz = 0, syz = 0;
    for (u32 i = 0; i < all; i++) {
        const double dx = g_patch.x[i] - cx, dy = g_patch.y[i] - cy, dz = g_patch.z[i] - cz;
        sxx += dx * dx, sxy += dx * dy, syy += dy * dy, sxz += dx * dz, syz += dy * dz;
    }
    double pa = 0, pb = 0;
    const double pdet = sxx * syy - sxy * sxy;
    if (pdet > 1e-6 * (sxx + syy) * (sxx + syy) && pdet > 1e-9) {
        pa = (sxz * syy - syz * sxy) / pdet;
        pb = (syz * sxx - sxz * sxy) / pdet;
        if (!(fabs(pa) < 1.0 && fabs(pb) < 1.0)) pa = pb = 0;       // steeper than any road: a level through the middle
    }
    double low = 0, high = 0;               // the corners themselves about the plane
    for (u32 i = 0; i < all; i++) {
        const double r = g_patch.z[i] - (cz + pa * (g_patch.x[i] - cx) + pb * (g_patch.y[i] - cy));
        low = std::min(low, r), high = std::max(high, r);
    }
    double space[16] = {};
    space[0] = g_patch.map[0], space[4] = g_patch.map[1], space[12] = g_patch.map[2];
    space[1] = g_patch.map[3], space[5] = g_patch.map[4], space[13] = g_patch.map[5];
    space[2] = -pa, space[6] = -pb, space[10] = 1, space[14] = -(cz - pa * cx - pb * cy);
    space[15] = 1;
    NativeShadow p = {};
    if (more) {
        p = g_frame.shadows[s.patch[id]];
    } else {
        p.kind = 0;
        p.dbg_car = (u16)(&s - g_shadow_cars.data() + 1);
        for (int k = 0; k < 4; k++) p.colour[k] = (float)(rgba >> (k * 8) & 255) / 128.0f;
        p.tex = native_texture(g_texture, g_frame_no);
        if (!p.tex) return false;
    }
    p.base = (float)cz;
    p.low = (float)low - 1.0f;
    p.high = (float)high + 0.10f;
    // the patch's size on the ground, for the shader to tell the ground from a wall by (native_shadow.frag, flatness)
    {
        const double lu = sqrt(g_patch.map[0] * g_patch.map[0] + g_patch.map[1] * g_patch.map[1]);
        const double lv = sqrt(g_patch.map[3] * g_patch.map[3] + g_patch.map[4] * g_patch.map[4]);
        p.metres[0] = lu > 1e-6 ? (float)(1.0 / lu) : 0.0f;
        p.metres[1] = lv > 1e-6 ? (float)(1.0 / lv) : 0.0f;
    }
    ShadowFrom from;
    if (!shadow_matrices(p, s, space, id, from)) {
        if (!more) return false;
        shadow_fx(id);                      // the patch stays as its polygons before this one made it
        return true;
    }
    if (more) {
        g_frame.shadows[s.patch[id]] = p;
        g_shadow_from[s.patch[id]] = from;
    } else {
        s.patch[id] = (int)g_frame.shadows.size();
        g_patch.shadow = s.patch[id];
        g_frame.shadows.push_back(p);
        g_shadow_from.push_back(from);
    }
    shadow_fx(id);
    return true;
}

// Where in its view a shadow can fall at all: its own space's box (u and v 0..1, the third from z0 to z1) by `now` (that space to
// the view's clip space) and, for the pictures between two frames, by `mid` too and as far again before it (2 mid - now: a picture
// rate that is no multiple of 60 has pictures earlier than halfway; native_vk.cpp, draw_shadows), as left, top, right, bottom in the
// view's -1..1.
// 2026-12-16 (the user's "Shadows, stripes, stalls"; his 01:57 log: every car shadow laid on over the whole picture): it gave up, the
// whole view, as soon as one corner of the box was behind the camera, which the player's own car's box (its cell 4 m towards the sun
// and 10 m away from it) nearly always has; and a box all behind the camera was the whole view too. Now the box's corners at the
// three times are one solid (the matrices of a picture between lie on the line between two of them, so each point of the box lies
// between its places there), the solid is cut by a plane just in front of the camera (its corners there, and where the lines between
// a corner in front and one behind cross the plane), what is left goes to the picture, its outline is cut by the view's edges, and
// the rectangle is about what remains: all of the box the view can show, and no more than its rectangle.
// 1: box has it (the corners all in front: their own rectangle, not yet cut by the view's edges, as before); 0: none of it can be on
// the picture; -1: not known (numbers that are not sane): it may be anywhere.
// uv: the part of the space's x and y to take (left, top, right, bottom), else all of it, 0..1 (T2: a car's outline)
static int shadow_reach(const double now[16], const double *mid, double z0, double z1, double box[4], const double *uv)
{
    double before[16];
    const double *at[3] = {now, mid, nullptr};
    if (mid) {
        for (int i = 0; i < 16; i++) before[i] = 2 * mid[i] - now[i];
        at[2] = before;
    }
    double c[24][3];                        // the corners: x, y, w of the view's clip space
    int n = 0, front = 0;
    double most = 0;
    for (const double *m : at) {
        if (!m) continue;
        for (int k = 0; k < 8; k++, n++) {
            const double u = uv ? (k & 1 ? uv[2] : uv[0]) : (k & 1 ? 1.0 : 0.0), v = uv ? (k & 2 ? uv[3] : uv[1]) : (k & 2 ? 1.0 : 0.0);
            const double z = k & 4 ? z1 : z0;
            c[n][0] = m[0] * u + m[4] * v + m[8] * z + m[12];
            c[n][1] = m[1] * u + m[5] * v + m[9] * z + m[13];
            c[n][2] = m[3] * u + m[7] * v + m[11] * z + m[15];
            if (!std::isfinite(c[n][0]) || !std::isfinite(c[n][1]) || !std::isfinite(c[n][2])) return -1;
            most = std::max(most, fabs(c[n][2]));
        }
    }
    if (!(most > 0 && most < 1e30)) return -1;
    const double edge_w = most * 1e-4;        // the plane: a ten-thousandth of the box's farthest corner in front of the camera
    for (int i = 0; i < n; i++) front += c[i][2] > edge_w;
    if (!front) return 0;                   // all of it behind the camera at every time
    box[0] = box[1] = 1e300, box[2] = box[3] = -1e300;
    if (front == n) {                       // all in front: the corners' own rectangle
        for (int i = 0; i < n; i++) {
            const double x = c[i][0] / c[i][2], y = c[i][1] / c[i][2];
            box[0] = std::min(box[0], x), box[2] = std::max(box[2], x);
            box[1] = std::min(box[1], y), box[3] = std::max(box[3], y);
        }
        return 1;
    }
    struct P2 {
        double x, y;
    };
    P2 p[24 + 12 * 12 + 1];
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (!(c[i][2] > edge_w)) continue;
        p[m++] = {c[i][0] / c[i][2], c[i][1] / c[i][2]};
        for (int j = 0; j < n; j++) {
            if (c[j][2] > edge_w) continue;
            const double t = (c[i][2] - edge_w) / (c[i][2] - c[j][2]);
            p[m++] = {(c[i][0] + t * (c[j][0] - c[i][0])) / edge_w, (c[i][1] + t * (c[j][1] - c[i][1])) / edge_w};
        }
    }
    // their outline (the convex hull, anticlockwise: Andrew's monotone chain)
    std::sort(p, p + m, [](const P2 &a, const P2 &b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    const auto turn = [](const P2 &o, const P2 &a, const P2 &b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    P2 hull[2 * (24 + 12 * 12) + 2];
    int h = 0;
    for (int i = 0; i < m; i++) {
        while (h >= 2 && turn(hull[h - 2], hull[h - 1], p[i]) <= 0) h--;
        hull[h++] = p[i];
    }
    for (int i = m - 2, low = h + 1; i >= 0; i--) {
        while (h >= low && turn(hull[h - 2], hull[h - 1], p[i]) <= 0) h--;
        hull[h++] = p[i];
    }
    if (h > 1) h--;                         // (the last is the first again)
    // cut by the view's four edges (Sutherland and Hodgman), each edge adding at most one corner
    P2 a[2 * (24 + 12 * 12) + 8], b[2 * (24 + 12 * 12) + 8];
    int na = h;
    for (int i = 0; i < h; i++) a[i] = hull[i];
    for (int e = 0; e < 4 && na > 0; e++) {
        const int axis = e & 1;             // 0 x, 1 y
        const double side = e < 2 ? -1.0 : 1.0;
        const auto in = [&](const P2 &q) { return side < 0 ? (axis ? q.y : q.x) >= -1.0 : (axis ? q.y : q.x) <= 1.0; };
        int nb = 0;
        for (int i = 0; i < na; i++) {
            const P2 &s = a[i], &q = a[(i + 1) % na];
            const bool si = in(s), qi = in(q);
            if (si) b[nb++] = s;
            if (si != qi) {
                const double sv = axis ? s.y : s.x, qv = axis ? q.y : q.x;
                const double t = (side - sv) / (qv - sv);
                b[nb++] = {s.x + t * (q.x - s.x), s.y + t * (q.y - s.y)};
            }
        }
        na = nb;
        for (int i = 0; i < nb; i++) a[i] = b[i];
    }
    if (na == 0) return 0;                  // in front of the camera, but off the view's edges
    for (int i = 0; i < na; i++) {
        box[0] = std::min(box[0], a[i].x), box[2] = std::max(box[2], a[i].x);
        box[1] = std::min(box[1], a[i].y), box[3] = std::max(box[3], a[i].y);
    }
    return 1;
}

// The frame is all read. A player's view that has shadows and none of the game's polygons to say where they go (every car far off)
// gets them after the last of its draws.
static void shadow_end()
{
    g_frame.shadow_level = (u8)shadows_level();
    // each car into the map by one view's draws: the view with the most of it (g_caster_of); a player's view before the mirror
    if (g_caster_of.size() == g_frame.casters.size()) {
        // A draw is written down as it begins and gets its vertices after: they are counted here, with the frame all read.
        // (Counted at the draw's start they were all 0: no view had "the most", every car's draws were dropped and no car
        // had a shadow from the sun at all - the user, 2026-11-23, after the first version of this.)
        for (ShadowCar &car : g_shadow_cars) memset(car.cast_verts, 0, sizeof car.cast_verts);
        for (size_t i = 0; i < g_frame.casters.size(); i++) {
            const CasterOf &of = g_caster_of[i];
            const u32 draw = g_frame.casters[i].draw;
            if (of.car < g_shadow_cars.size() && of.target < 16 && draw < g_frame.draws.size())
                g_shadow_cars[of.car].cast_verts[of.target] += g_frame.casters[i].ranges ? g_frame.casters[i].verts : g_frame.draws[draw].count;
        }
        size_t kept = 0;
        for (size_t i = 0; i < g_frame.casters.size(); i++) {
            const CasterOf &of = g_caster_of[i];
            if (of.car >= g_shadow_cars.size()) continue;
            const ShadowCar &s = g_shadow_cars[of.car];
            u32 best = 0;
            for (u32 id : {1u, 2u, 7u})
                if (s.cast_verts[id] > (best ? s.cast_verts[best] : 0u)) best = id;
            if (of.target == best || !best) g_frame.casters[kept++] = g_frame.casters[i];
        }
        g_frame.casters.resize(kept);
    }
    // the mirror's shadows: before the draw its first shadow polygon stood at; with no such polygon, before the first of its draws
    // that blends and writes no depth (the smoke, the flares, the glass); with none of those, after all of it
    g_frame.rvm_shadow_at = g_shadow_rvm_at;
    if (g_frame.rvm_shadow_at == ~0u) {
        g_frame.rvm_shadow_at = (u32)g_frame.draws.size();
        for (size_t i = 0; i < g_frame.draws.size(); i++) {
            const NativeDraw &d = g_frame.draws[i];
            if (d.target == 7 && d.count && d.blend != NB_OPAQUE && !d.depth_write) {
                g_frame.rvm_shadow_at = (u32)i;
                break;
            }
        }
    }
    if (g_frame.shadows.empty()) return;
    // Each shadow went over its whole view, pixel by pixel, to find the few it falls on: with a dozen cars that is two dozen
    // pictures' worth of pixels (2026-11-17). Its own space is a box about the car, and the box's corners on the picture say where
    // to look. For the pictures between two frames: the box halfway too, and as far again before that (a picture rate that is
    // no multiple of 60 has pictures earlier than halfway, shown by going on past it: native_vk.cpp, draw_shadows).
    const bool known = g_shadow_from.size() == g_frame.shadows.size();
    for (size_t i = 0; i < g_frame.shadows.size(); i++) {
        NativeShadow &s = g_frame.shadows[i];
        if (s.kind == 3) continue;                  // the lamps': shadow_lamps has it
        s.box[0] = s.box[1] = -1, s.box[2] = s.box[3] = 1;
        if (!known) continue;
        const ShadowFrom &f = g_shadow_from[i];
        const double z0 = s.kind == 1 ? 0.0 : (double)s.low, z1 = s.kind == 1 ? 1.75 : (double)s.high;
        double now[4];
        // T2 (2026-12-17, the user's «Да, всё вместе»): a sun shadow over its car's outline as the sun sees it (shadow_sun's foot,
        // half a metre more each way), widened by its soft edge at its widest (soft, and high for each 1 of the third up to z1) and 3 %
        // of the cell: the cell holds that car alone, so outside it the map has nothing and the shadow is none - the same picture. The
        // whole cell (4 m towards the sun, 10 m away from it) held the chase camera itself, and the player's shadow went over the whole
        // picture (his 20:53 log: 2.08 M pixels a picture at half size, the picture's all). HP2_SHFOOT=0: the whole cell.
        static const bool foot_on = !(getenv("HP2_SHFOOT") && atoi(getenv("HP2_SHFOOT")) == 0);
        double uv[4];
        const bool by_foot = foot_on && s.kind == 1 && s.foot[0] < s.foot[2] && s.foot[1] < s.foot[3];
        if (by_foot) {
            const double m = (double)s.soft + (double)s.high * z1 + 0.03;
            uv[0] = std::max((double)s.foot[0] - m, 0.0), uv[1] = std::max((double)s.foot[1] - m, 0.0);
            uv[2] = std::min((double)s.foot[2] + m, 1.0), uv[3] = std::min((double)s.foot[3] + m, 1.0);
        }
        const int seen = (by_foot && !(uv[0] < uv[2] && uv[1] < uv[3])) ? 0
                       : shadow_reach(f.now, f.has_mid ? f.mid : nullptr, z0, z1, now, by_foot ? uv : nullptr);
        if (seen < 0) continue;                     // may be anywhere: the whole view
        if (seen == 0) {                            // none of it on the picture: not drawn (draw_shadows, "off the picture")
            s.box[0] = s.box[1] = 1, s.box[2] = s.box[3] = -1;
            continue;
        }
        const double mx = 0.02 + 0.05 * (now[2] - now[0]), my = 0.02 + 0.05 * (now[3] - now[1]);
        s.box[0] = (float)std::max(now[0] - mx, -1.0), s.box[1] = (float)std::max(now[1] - my, -1.0);
        s.box[2] = (float)std::min(now[2] + mx, 1.0), s.box[3] = (float)std::min(now[3] + my, 1.0);
    }
    for (u32 id = 1; id <= 2; id++) {
        if (g_shadow_fx[id]) continue;
        bool any = false;
        for (const NativeShadow &s : g_frame.shadows) any |= s.target == id;
        if (!any) continue;
        u32 at = 0;
        for (size_t i = 0; i < g_frame.draws.size(); i++)
            if (g_frame.draws[i].target == id && g_frame.draws[i].count) at = (u32)i + 1;
        if (!at) continue;
        NativeFx f = {};
        f.at = at;
        f.kind = FX_SHADOW;
        f.target = (u8)id;
        size_t where = 0;
        while (where < g_frame.fx.size() && g_frame.fx[where].at <= at) where++;
        g_frame.fx.insert(g_frame.fx.begin() + where, f);
    }
    // Shadows: Optimized as the PS2 had them (2026-12-17, the user: «упрощай optimized как в оригинале без теней на машинах»): the
    // game's shadows lie on the ground and never on a car, its own or another's; a car's dark side is its lighting's. So a players'
    // view's shadows are laid on before its first car's draw (NativeDraw::car): the depth then is the world's alone, and the cars
    // drawn after cover them. (A world draw after the first car's gets none.) High and Very High too (shadows_before_cars), and the
    // mirror's there: before its first car's draw
    if (shadows_before_cars()) {
        for (size_t i = 0; i < g_frame.draws.size() && i < g_frame.rvm_shadow_at; i++) {
            const NativeDraw &d = g_frame.draws[i];
            if (d.target == 7 && d.count && d.car) {
                g_frame.rvm_shadow_at = (u32)i;
                break;
            }
        }
        for (u32 id = 1; id <= 2; id++) {
            u32 first = UINT32_MAX;
            for (size_t i = 0; i < g_frame.draws.size(); i++) {
                const NativeDraw &d = g_frame.draws[i];
                if (d.target == id && d.count && d.car) {
                    first = (u32)i;
                    break;
                }
            }
            if (first == UINT32_MAX) continue;
            for (size_t k = 0; k < g_frame.fx.size(); k++) {
                NativeFx f = g_frame.fx[k];
                if (f.kind != FX_SHADOW || f.target != id || f.at <= first) continue;
                g_frame.fx.erase(g_frame.fx.begin() + k);
                f.at = first;
                size_t where = 0;
                while (where < g_frame.fx.size() && g_frame.fx[where].at < first) where++;
                g_frame.fx.insert(g_frame.fx.begin() + where, f);
                break;
            }
        }
    }
}

// ---- Ambient Occlusion (Options > Graphics > Advanced; the user, 2026-11-17: once more, on and off, done the better way) -------
// A race's views are shaded where surfaces meet, from the picture's own depth (native_ao.frag). It goes over the picture after the
// last of a view's draws that are solid, before all that is transparent and before the cars' shadows: the smoke, the glass and
// the shadows' edges are drawn over it, untouched by it. The first one (removed 2026-11-14) went over the finished picture.
// Cars shade nothing round them (the user, 2026-11-26, code word ПОРА111: "a big halo round the car"; their bodies keep their
// shade): at a view's first draw of a car's (NativeDraw::car) its depth is copied, FX_AO_WORLD, and the road and the walls are
// shaded by that, a world with no car in it; a car's own pixels by the whole depth (native_ao.frag).
static void ao_end()
{
    if (!ao_on()) return;
    for (u32 id = 1; id <= 2; id++) {
        u32 at = 0;
        for (size_t i = 0; i < g_frame.draws.size(); i++) {
            const NativeDraw &d = g_frame.draws[i];
            if (d.target == id && d.count && d.depth_write && d.blend == NB_OPAQUE) at = (u32)i + 1;
        }
        if (!at) continue;
        // never over the shadows, wherever a solid draw may come in the lists; Optimized's go before the cars (shadow_end) and the
        // cars keep their AO: the AO there goes over them
        for (const NativeFx &other : g_frame.fx)
            if (other.kind == FX_SHADOW && other.target == id && other.at < at && !shadows_before_cars()) at = other.at;
        u32 target = 0, pack = 0;
        for (const auto &v : g_view_pack)
            if (v.target && v.pack && LW(v.target) == id) target = v.target, pack = v.pack;
        if (!target) continue;
        const int half_w = LW(target + 0x1c) / 2, half_h = LW(target + 0x20) / 2;
        if (half_w <= 0 || half_h <= 0) continue;
        float p[16], q[8];
        read_quads(pack, p, 4);
        read_quads(pack + 64, q, 2);
        double view[16], back[16];
        clip_matrix_d(view, p, q, nullptr, half_w, half_h, depth_scale(target));
        if (!invert4d(view, back)) continue;
        // the camera: where the picture's rays meet, which the view takes to (0, 0, z, 0). The world is taken about it: what the
        // shader works with is then metres from the camera, not places thousands of metres from the track's corner.
        if (!(fabs(back[11]) > 1e-30)) continue;
        const double eye[3] = {back[8] / back[11], back[9] / back[11], back[10] / back[11]};
        const double shift[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -eye[0], -eye[1], -eye[2], 1};
        double to[16];
        mul_d(to, shift, back);
        NativeFx f = {};
        f.at = at;
        f.kind = FX_AO;
        f.target = (u8)id;
        f.rect[0] = (float)(s32)LW(target + 0x14);
        f.rect[1] = (float)(s32)LW(target + 0x18);
        f.rect[2] = (float)(s32)LW(target + 0x1c);
        f.rect[3] = (float)(s32)LW(target + 0x20);
        for (int i = 0; i < 16; i++) f.m[i] = (float)to[i];
        // the world's depth, before the view's first car (a world draw after it counts as a car's: it is shaded, it shades nothing)
        for (u32 i = 0; i < at; i++) {
            const NativeDraw &d = g_frame.draws[i];
            if (d.target != id || !d.count || !d.car) continue;
            NativeFx w = {};
            w.at = i;
            w.kind = FX_AO_WORLD;
            w.target = (u8)id;
            memcpy(w.rect, f.rect, sizeof w.rect);
            size_t before = 0;
            while (before < g_frame.fx.size() && g_frame.fx[before].at < i) before++;
            g_frame.fx.insert(g_frame.fx.begin() + before, w);
            f.world = true;
            break;
        }
        size_t where = 0;                   // before what else is laid over the picture at that draw: the shadows, the fog
        while (where < g_frame.fx.size() && g_frame.fx[where].at < at) where++;
        g_frame.fx.insert(g_frame.fx.begin() + where, f);
    }
}

// ---- Bloom (Options > Graphics > Advanced; the user, 2026-12-04: NFS ProStreet's, one to one) --------------------------------------
// ProStreet lays its bloom on in the visual treatment, the last pass of the 3D picture before its HUD: here after the last of a
// view's draws (its target's), after what else is laid over it there (the shadows, the fog), before the 2D. In a race, as the AO.
bool native_hdr_scene();                    // native_vk.cpp: HDR on, on a display in HDR
// (and HDR's scene, on a display in HDR: the same place, before the 2D; native_bloom.frag, hdr_scene)
static void bloom_end()
{
    static const char *env = getenv("HP2_BLOOM");
    if (!((env ? atoi(env) : g_cfg.bloom) || native_hdr_scene()) || !pc_racing()) return;
    for (u32 id = 1; id <= 2; id++) {
        u32 at = 0;
        // after the view's last draw, or before its speed blur: the blur lays the last frame (already with its bloom) over the view
        // again and again, and with the picture's light past white kept that piled up into a white screen under nitro (the user,
        // 2026-12-04: "можно не учитывать в блум размытие в принципе")
        u32 blur_at = 0;
        for (size_t i = 0; i < g_frame.draws.size(); i++)
            if (g_frame.draws[i].target == id && g_frame.draws[i].count) {
                at = (u32)i + 1;
                if (g_frame.draws[i].blur && !blur_at) blur_at = (u32)i + 1;
            }
        if (blur_at) at = blur_at - 1;
        if (!at) continue;
        u32 target = 0;
        for (const auto &v : g_view_pack)
            if (v.target && LW(v.target) == id) target = v.target;
        if (!target) continue;
        NativeFx f = {};
        f.at = at;
        f.kind = FX_BLOOM;
        f.target = (u8)id;
        f.rect[0] = (float)(s32)LW(target + 0x14);
        f.rect[1] = (float)(s32)LW(target + 0x18);
        f.rect[2] = (float)(s32)LW(target + 0x1c);
        f.rect[3] = (float)(s32)LW(target + 0x20);
        if (f.rect[2] <= 0 || f.rect[3] <= 0) continue;
        size_t where = 0;
        while (where < g_frame.fx.size() && g_frame.fx[where].at <= at) where++;
        g_frame.fx.insert(g_frame.fx.begin() + where, f);
    }
}

// The game's blend with the last picture (DisplayBlendPrevious: the trail at a boost, the zone's and the replay's cameras) lays
// the last frame over the view. On a PS2 that is the whole frame buffer, its 2D too: the HUD's see-through boxes were laid over
// themselves again each frame and went near black, and its changing figures doubled (the release repo's issue #69; NFS
// Underground 2 has its trail under the HUD). The copy for the next frame is taken after the views' last draw (players 1 and 2,
// the trail itself and what Bloom and the rest lay over them included), before the 2D. A frame that reads the last picture
// after that place, or has no view, keeps the copy at its end, as before (native_vk.cpp, prev_take).
static void prev_end()
{
    size_t at = 0, reads = 0;
    for (size_t i = 0; i < g_frame.draws.size(); i++) {
        const NativeDraw &d = g_frame.draws[i];
        if (d.rt == NATIVE_RT_PREVIOUS) reads = i + 1;
        if (d.count && (d.target == 1 || d.target == 2)) at = i + 1;
    }
    if (!reads || !at || reads > at) return;
    NativeFx f = {};
    f.at = (u32)at;
    f.kind = FX_PREV;
    size_t where = 0;
    while (where < g_frame.fx.size() && g_frame.fx[where].at <= at) where++;
    g_frame.fx.insert(g_frame.fx.begin() + where, f);
}

// RemapLinearIntoClut8's order: of each 32 entries, the second 8 and the third 8 trade places
static void read_palette(NativeFx &f, u32 addr)
{
    for (u32 k = 0; k < 256; k++)
        f.palette[k] = LW(addr + ((k & ~0x18u) | (k & 8) << 1 | (k & 0x10) >> 1) * 4);
}

void HOOK_eAttachFog__FP9eDmaChainUi(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    orig(c);
    if (!LW(kDrawFog)) return;
    for (u32 id = 1; id <= 2; id++)
        if (u32 target = active_view_target(id)) {
            NativeFx &f = add_fx(FX_FOG, target);
            f.darken = LW(id == 1 ? kFogMode1 : kFogMode2) == 1;
            read_palette(f, kFogPalette + (id - 1) * 1024);
        }
}

void HOOK_eAttachDepthOfField__FP9eDmaChainUiUi(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    orig(c);
    if (!c.r[2].w[0]) return;                           // nothing out of focus
    for (u32 id = 1; id <= 2; id++)
        if (u32 target = active_view_target(id)) read_palette(add_fx(FX_DOF, target), kFocusPalettes + (id - 1) * 1024);
}

void HOOK_eAttachBlackAndWhite__FP9eDmaChainUiUi(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    u32 force = LW(c.r[28].w[0] - 24048);               // ForceBlackAndWhite
    orig(c);
    for (u32 id = 1; id <= 2; id++) {
        u32 view = pc_call(0x107c90, id);
        if (!view) continue;
        u32 target = LW(view + 48);
        if (!target) continue;
        if (force || (LB(view + 4) && LW(target + 8) && LW(view + 116))) add_fx(FX_GREY, target);
#ifdef HP2_DEBUGCAM
        // Photo Mode's filter (photomode.cpp): over the view as the black and white is, before the 2D (native_post.frag, mode 5)
        // and its own effects in the same pass (Film Grain, Letterbox): photo is then 255 with no filter
        int pc_photo_filter();
        int pc_photo_own_effect();
        const int filter = pc_photo_filter(), own = pc_photo_own_effect();
        if ((filter || own) && id == 1) {
            NativeFx &f = add_fx(FX_GREY, target);
            f.photo = filter ? (u8)filter : 255;
            f.photo_fx = (u8)own;
        }
#endif
    }
}

// The sun's flare looks at the Z buffer over the sun: the queue's rects go to where the game wants them, from the last frame's depth, as the
// GS's frame was the last one by then too. The rest is FetchVRAM's own: the stage moves to the list of those done.
//
// When, 2026-11-26. On the PS2 FetchVRAM came from the render stage queue's interrupt, once the GS had drawn the frame, and the game
// was at the next one meanwhile. Here it comes at the hand-over, and it waited there for the renderer's thread and then for the
// GPU to finish the whole frame: the game and the card took turns, a frame's time was the one's and the other's added. But the words
// are read by one function only, StuffSun (0x1252b0: it counts the sky's pixels of its view's 32 x 32 at 0x2e03d0 + 4112 a view,
// then asks for the next rects; nothing else addresses that buffer), at the start of the player's view of the NEXT frame. So
// FetchVRAM now only notes which rect goes where, and the words are fetched when StuffSun is about to read them (HOOK_StuffSun),
// or at the latest before the next hand-over (native_end_frame: after it the renderer would put the next frame's rects in their
// place). The same rects of the same frame into the same words as before, only later: the world's step, the culling, the
// reflections' views run while the GPU draws. And the GPU says when the rects are copied, before the frame's last passes
// (native_vk.cpp, depth_send_early), so that wait is shorter still.
// HP2_DEPTHLATE=0: fetched here, as it was. The queue (hand_over) keeps its own way: no wait, the last frame the renderer has done.
static const bool g_depth_late = !(getenv("HP2_DEPTHLATE") && atoi(getenv("HP2_DEPTHLATE")) == 0);
struct DepthWant {
    u32 to;                                 // where the game wants the words
    NativeDepthRect r;
};
static std::vector<DepthWant> g_depth_wants;
static u32 g_depth_want_of;                 // the frame they are of (NativeFrame::handed)

static void depth_fill(const DepthWant &w, bool idle)
{
    static std::vector<uint32_t> words;
    words.resize((size_t)w.r.w * w.r.h);
    if (!words.empty() && native_vk_depth(w.r, words.data(), idle)) memcpy(host(w.to), words.data(), words.size() * 4);
}

static void depth_settle()
{
    if (g_depth_wants.empty()) return;
    if (native_depth_wait(g_depth_want_of)) {
        // the working build (2026-12-02): the GPU's fence for that depth and its copy, a phase of its own (it was "other")
        Phase timed(PH_WAIT_DEPTH);
        for (const DepthWant &w : g_depth_wants) depth_fill(w, true);
    }
    g_depth_wants.clear();
}

void HOOK_FetchVRAM__FP12eRenderStage(Ctx &c, void (*orig)(Ctx &))
{
    (void)orig;
    u32 stage = c.r[4].w[0], head = stage + 80, done = stage + 88;
    while (LW(head) != head) {
        u32 n = LW(head), next = LW(n), prev = LW(n + 4);
        SW(prev, next);
        SW(next + 4, prev);
        u32 tail = LW(done + 4);
        SW(tail, n);
        SW(done + 4, n);
        SW(n + 4, tail);
        SW(n, done);
        const DepthWant w = {LW(n + 8), {(int)LH(n + 20), (int)LH(n + 22), (int)LH(n + 24), (int)LH(n + 26)}};
        // With the queue (hand_over) the game does not wait for the renderer here: the depth is that of the last frame the renderer
        // has done, a frame older
        if (g_queue_now) {
            depth_fill(w, false);
        } else if (g_depth_late) {
            if (g_depth_wants.empty()) g_depth_want_of = g_hand_count;
            else if (g_depth_want_of != g_hand_count) depth_settle(), g_depth_want_of = g_hand_count;     // (not to be: settled at the hand-over)
            g_depth_wants.push_back(w);
        } else {
            // the last frame is the one handed over a moment ago: till it is with the GPU
            native_render_wait();
            Phase timed(PH_WAIT_DEPTH);
            depth_fill(w, true);
        }
    }
}

// the words StuffSun is about to read: fetched now (HOOK_FetchVRAM)
void HOOK_StuffSun__FP5eView(Ctx &c, void (*orig)(Ctx &))
{
    depth_settle();
    orig(c);
}

// A Flailer poly's box: the polys are a list at +36 of a strip, their vertices' x and y at +0x10 and +0x14 of each 16 bytes
struct PolyBox {
    u32 poly;
    float x0, x1, y0, y1;
};
static PolyBox poly_box(u32 p)
{
    PolyBox b = {p, 1e9f, -1e9f, 1e9f, -1e9f};
    for (int i = 0; i < 4; i++) {
        float x, y;
        memcpy(&x, host(p + 0x10 + i * 16), 4);
        memcpy(&y, host(p + 0x14 + i * 16), 4);
        b.x0 = std::min(b.x0, x), b.x1 = std::max(b.x1, x);
        b.y0 = std::min(b.y0, y), b.y1 = std::max(b.y1, y);
    }
    return b;
}

// The lines of text on the screen: one message is often several objects, a word each ("LED" "A LAP" "+1000"), and each is a strip of
// its own. Narrowed one by one, the words of a line sat at different anchors (the screen's middle and its right edge) and came apart. So
// the polys of all strips, of every layer, are put together into lines first, as a frame's first RenderLayer comes: polys within
// 32 pixels across and touching up and down are one line, and every poly gets the middle of its line.
static std::unordered_map<u32, float> g_poly_line;

// a letter's quad: the HUD's fonts are well under 40 pixels a glyph
static bool glyph(const PolyBox &b) { return b.x1 - b.x0 <= 40 && b.y1 - b.y0 <= 40; }
static u32 g_lines_frame = ~0u;

static void find_lines(u32 manager)
{
    std::vector<PolyBox> boxes;
    for (int layer = 0; layer < 29; layer++) {
        u32 head = manager + layer * 8;
        int strips = 0;
        for (u32 st = LW(head); st != head && st && strips < 4096; st = LW(st), strips++) {
            u32 polys = st + 36;
            int n = 0;
            for (u32 p = LW(polys); p != polys && p && n < 4096; p = LW(p), n++) boxes.push_back(poly_box(p));
        }
    }
    // union-find over the boxes, sorted by x so that only neighbours across are looked at
    std::sort(boxes.begin(), boxes.end(), [](const PolyBox &a, const PolyBox &b) { return a.x0 < b.x0; });
    std::vector<int> up(boxes.size());
    for (size_t i = 0; i < up.size(); i++) up[i] = (int)i;
    auto root = [&](int i) {
        while (up[i] != i) i = up[i] = up[up[i]];
        return i;
    };
    for (size_t i = 0; i < boxes.size(); i++)
        for (size_t j = i + 1; j < boxes.size() && boxes[j].x0 - boxes[i].x1 < 32; j++) {
            // a gap in x under 32 (or overlap), and in y no more than 4: the same line, or the line under it
            if (boxes[j].y0 > boxes[i].y1 + 4 || boxes[i].y0 > boxes[j].y1 + 4) continue;
            // only letters make a line: a backdrop, a bar or a panel is no word of one, and through it the lights under the mirror took the
            // right edge's anchor from the panel beside them
            if (!glyph(boxes[i]) || !glyph(boxes[j])) continue;
            up[root((int)j)] = root((int)i);
        }
    std::vector<float> lo(boxes.size(), 1e9f), hi(boxes.size(), -1e9f);
    for (size_t i = 0; i < boxes.size(); i++) {
        int r = root((int)i);
        lo[r] = std::min(lo[r], boxes[i].x0), hi[r] = std::max(hi[r], boxes[i].x1);
    }
    g_poly_line.clear();
    for (size_t i = 0; i < boxes.size(); i++) {
        if (!glyph(boxes[i])) continue;                     // the rest keeps its strip's own span, as before
        int r = root((int)i);
        g_poly_line[boxes[i].poly] = (lo[r] + hi[r]) / 2;
    }
}

void HOOK_RenderLayer__20FlailerRenderManageriP5eView(Ctx &c, void (*orig)(Ctx &))
{
    if (g_lines_frame != g_frame_no) {
        g_lines_frame = g_frame_no;
        if (g_frame.wide) find_lines(c.r[4].w[0]);
        else g_poly_line.clear();
    }
    pc_loading_no_song();           // (the menus' tick has shown it again by now; hidden before it is drawn)
#ifdef HP2_DEBUGCAM
    {
        bool pc_photo_on();
        void pc_photo_screens(int what);
        if (pc_photo_on()) pc_photo_screens(2);     // Photo Mode, a trial build's: what came up since (a song's window) hidden again
    }
#endif
    pc_fonts_remade();              // (the race's fonts are loaded with the race: no menu tick runs then)
    Phase timed(PH_HUD);
    orig(c);
}

void HOOK_Render__12FlailerStripP5eView(Ctx &c, void (*orig)(Ctx &))
{
    u32 strip = c.r[4].w[0], head = strip + 36;
    std::vector<StripSpan> polys;
    for (u32 p = LW(head); p != head && p; p = LW(p)) {
        PolyBox b = poly_box(p);
        auto line = g_poly_line.find(p);
        polys.push_back({b.x0, b.x1, line != g_poly_line.end() ? line->second : 1e9f});
    }
    std::sort(polys.begin(), polys.end(), [](const StripSpan &a, const StripSpan &b) { return a.x0 < b.x0; });
    g_strip_spans.clear();
    for (const StripSpan &s : polys) {
        // the gaps inside a text are well under this, the lights and the right panel are 60 pixels apart
        if (!g_strip_spans.empty() && s.x0 - g_strip_spans.back().x1 < 32) {
            StripSpan &last = g_strip_spans.back();
            last.x1 = std::max(last.x1, s.x1);
            if (last.whole > 1e8f) last.whole = s.whole;
        } else {
            g_strip_spans.push_back(s);
        }
    }
    for (StripSpan &s : g_strip_spans)
        if (s.whole > 1e8f) s.whole = (s.x0 + s.x1) / 2;   // a strip the lines did not see (drawn outside RenderLayer)
    // whose packets these are (g_packet_who): the strip's object; a strip chained to this one renders inside this call and counts on
    const u64 group_was = g_hud_group;
    const u32 index_was = g_hud_index;
    const bool outer = g_hud_strips++ == 0;
    if (outer) {
        const u32 object = LW(strip + 8);
        g_hud_group = hud_group(1, object, g_hud_times[object]++);
        g_hud_index = 0;
        const u32 across = object ? LW(object + 48) : 0;
        memcpy(&g_hud_x, &across, 4);
    }
    orig(c);
    g_hud_strips--;
    if (outer) g_hud_group = group_was, g_hud_index = index_was;
    g_strip_spans.clear();
}

// TrackMap::Render (0x1bade8): the map on the HUD, its pieces and the cars' markers. Its packets are the map's (g_packet_who).
void HOOK_Render__8TrackMap(Ctx &c, void (*orig)(Ctx &))
{
#ifdef HP2_DEBUGCAM
    bool pc_photo_on();
    if (pc_photo_on()) return;              // Photo Mode, a trial build's: no HUD, its map neither
#endif
    const u64 group_was = g_hud_group;
    const u32 index_was = g_hud_index;
    g_hud_group = hud_group(2, c.r[4].w[0], 0);
    g_hud_index = 0;
    orig(c);
    g_hud_group = group_was, g_hud_index = index_was;
}

static u32 g_added_strips;                  // strips handed to the lists: HP2_LODLOG takes a car's share of them

void HOOK_AddData__12eDmaDataListUsPvUsUs(Ctx &c, void (*orig)(Ctx &))
{
    if ((c.r[5].w[0] & 0xffff) == EDMA_STRIP) g_added_strips++;
    if ((c.r[5].w[0] & 0xffff) == EDMA_DIRECT) tag_2d(c.r[6].w[0]);
    orig(c);
}

void HOOK_RenderScreenPrintf(Ctx &c, void (*orig)(Ctx &))
{
    g_printf_now = true;
    orig(c);
    g_printf_now = false;
}

// Wider than the PS2's: the projection takes less of x for the same pixels, and the clip volume, which the game culls by, takes more.
// ---- eModel::RenderStrips (0x10dd58) ---------------------------------------------------------------
// The game's loop that hands a model's visible strips to the lists, a strip at a time: on a far view with every object at its most
// detailed model that is 65 thousand strips a frame, and as generated code (registers in memory, a call for each list entry) it was the
// heaviest function of the game's thread. Here it is as the port's own code, statement for statement what the game's does: the same
// reads, the same writes in the same order, the game's own functions called for everything that is not the loop itself (the textures'
// lists, the alpha keys and their depth, the blended copies). eDmaDataList's AddData, SetLocalWorldMatrix, SetLightContext and
// SetLightMaterial (0x104a20, 0x104b88, 0x104c18, 0x104bd0) are done in place, with their counters and frame memory as theirs.
// HP2_NORSNATIVE=1: the game's code. HP2_RSCHECK=<n>: every n-th call runs both on the same memory and compares all of it after
// (run it with HP2_NOMEMWATCH=1: the check writes every page back).
void F_0010c878(Ctx &c);                    // eModel::ApplyReplacementTextureTable
void F_00105838(Ctx &c);                    // eGetCurrentRenderTarget
void F_00107ca8(Ctx &c);                    // eGetCurrentView
void F_00116a68(Ctx &c);                    // elGetDefaultLightMaterial
void F_00104df0(Ctx &c);                    // eCreateActiveTexture(TextureInfo *)
void F_00105158(Ctx &c);                    // eNewAlphaSortKey
void F_0010cbf8(Ctx &c);                    // GetAABBZDepth(out, min, max, local world, view)
void F_00250288(Ctx &c);                    // bMemCpy
void F_0010d778(Ctx &c);                    // DoBlendingOnStrip(solid, strip, copy, matrix)

static u64 g_rs_alpha, g_rs_blend, g_rs_made, g_rs_replaced, g_rs_no_key;    // HP2_RSCHECK: the rarer ways through, so far
static inline void rs_arg(Ctx &c, int r, u32 v) { c.r[r].d[0] = (u64)(s64)(s32)v; }

// eDmaDataList::AddData, with what HOOK_AddData counts
static inline void rs_add_data(u32 gp, u32 list, u32 type, u32 data, u32 qwords, u32 parameter)
{
    if (type == EDMA_STRIP) g_added_strips++;
    const u32 pos = LW(gp - 19388), end = LW(gp - 19384), next = pos + 16;
    if (!((u64)(s64)(s32)next < (u64)(s64)(s32)end)) {       // FRAME_MALLOC's failure
        const u32 failed = LW(gp - 19368);
        SW(gp - 19372, 1);
        SW(gp - 19368, failed + 16);
        return;
    }
    SW(gp - 19388, next);
    const u32 tail = LW(list + 4);
    SH(pos + 4, (u16)type);
    SW(tail, pos);
    SH(pos + 6, (u16)parameter);
    SH(pos + 8, 1);
    SH(pos + 10, (u16)qwords);
    SW(pos + 12, data);
    SW(list + 4, pos);
    SW(pos, 0);
}

// SetLocalWorldMatrix, SetLightContext, SetLightMaterial: the list's field at `field`, the call counted at `stat` and the hit at +4
static inline void rs_set(u32 gp, u32 list, u32 field, u32 stat, u32 value, u32 type, u32 qwords, u32 parameter)
{
    const u32 calls = LW(stat), was = LW(list + field);
    SW(stat, calls + 1);
    if (was == value) {
        SW(stat + 4, LW(stat + 4) + 1);
        return;
    }
    SW(list + field, value);
    rs_add_data(gp, list, type, value, qwords, parameter);
}

// a run's node: AddData's, of the port's kind. False: no room in the frame's memory
static inline bool rs_add_run(u32 gp, u32 list, u32 run, u32 strips, u32 parameter)
{
    const u32 pos = LW(gp - 19388), end = LW(gp - 19384), next = pos + 16;
    if (!((u64)(s64)(s32)next < (u64)(s64)(s32)end)) return false;
    SW(gp - 19388, next);
    const u32 tail = LW(list + 4);
    SH(pos + 4, (u16)EDMA_RUN);
    SW(tail, pos);
    SH(pos + 6, (u16)parameter);
    SH(pos + 8, (u16)strips);
    SH(pos + 10, (u16)g_frame_no);
    SW(pos + 12, run);
    SW(list + 4, pos);
    SW(pos, 0);
    return true;
}
// the world's objects by the card: a bin's node (EDMA_OBJECTS, obj_marker), +10 the frame, +12 the bin. FRAME_MALLOC's failure as
// AddData's: none put, the failure counted
static inline bool rs_add_obj(u32 gp, u32 list, u32 bin)
{
    const u32 pos = LW(gp - 19388), end = LW(gp - 19384), next = pos + 16;
    if (!((u64)(s64)(s32)next < (u64)(s64)(s32)end)) {
        SW(gp - 19372, 1);
        SW(gp - 19368, LW(gp - 19368) + 16);
        return false;
    }
    SW(gp - 19388, next);
    const u32 tail = LW(list + 4);
    SH(pos + 4, (u16)EDMA_OBJECTS);
    SW(tail, pos);
    SH(pos + 6, 0);
    SH(pos + 8, 1);
    SH(pos + 10, (u16)g_frame_no);
    SW(pos + 12, bin);
    SW(list + 4, pos);
    SW(pos, 0);
    return true;
}

// (stage 8) the eModel whose eModel::Render is on the stack: its RenderStrips reads the table DetermineVisibleStrips left (not the
// driver's bones' calls, whose tables are their own)
static u32 g_model_now;
static int obj_car_emit(Ctx &c, u32 solid, u32 local_world, u32 light_context, u32 mask, u32 target_id, u32 cur_view, u32 default_material,
                        u32 gp, const u32 **keep);
static void render_strips_native(Ctx &c)
{
    const u32 self = c.r[4].w[0], local_world = c.r[5].w[0], light_context = c.r[6].w[0], flags = c.r[7].w[0], blend = c.r[8].w[0];
    const u32 gp = c.r[28].w[0], sp = c.r[29].w[0] - 256;
    const u64 ra = c.r[31].d[0];
    const u32 solid = LW(self + 12);
    if (!solid) {
        c.r[2].d[0] = 0;
        return;
    }
    rs_arg(c, 29, sp);
    u32 mask = 0;
    if (!LW(gp - 25040) || (flags & 1)) mask = 256;
    if (flags & 2) mask |= 128;
    if (!light_context) mask |= 448;
    if (LW(self + 16)) {
        g_rs_replaced++;
        rs_arg(c, 4, self);
        c.r[31].d[0] = 0x10de00;
        F_0010c878(c);
    }
    c.r[31].d[0] = 0x10de08;
    F_00105838(c);
    const u32 target = c.r[2].w[0], target_id = LW(target);
    const u32 opaque_off = (flags & 16) ? 1 : LW(target + 84);      // with it, a strip of an alpha texture is left out
    const u32 alpha_only = (flags & 8) ? 1 : 0;                     // with it, a strip of any other
    c.r[31].d[0] = 0x10de48;
    F_00107ca8(c);
    const u32 cur_view = c.r[2].w[0];
    const u32 view_matrix = LW(cur_view + 68);
    c.r[31].d[0] = 0x10de54;
    F_00116a68(c);
    const u32 default_material = c.r[2].w[0];
    const u32 textures = LW(solid + 184);
    u32 run = 0x2d0c80, strip = LW(run), count = 0, last_active = 0;
    const u32 alpha_list = 0x2c94a8 + target_id * 12, list_off = (target_id << 5) + 16;
    // The direct output (above): the strips known by their address, one after another into one list, are held back as a run (out)
    // and handed out as one node when anything else is to go into that list, or a function of the game's is to run.
    // A car's strips too (2026-11-24; HP2_DIRECTCARS=0: a node a strip, as before). All a car's draws need of the list is the
    // node's address (whose car: mid_owner_of) and the draw itself (its shadow, its move between two pictures), and a run's node
    // lies in the car's part of the frame's memory as its strips' nodes did. Not the player's own car in the player's view while
    // its mirrors may show the mirror's picture: a glass is told from the other strips one by one as the list is read
    // (mirror_glass_now).
    static const bool cars_direct = !(getenv("HP2_DIRECTCARS") && atoi(getenv("HP2_DIRECTCARS")) == 0);
    const bool glass_car = g_in_car_render && g_cfg.side_mirrors && g_cfg.reflections && target_id == 1 && g_car_now && g_car_now == pc_player_car() &&
                           !pc_two_player_race();
    const bool direct = direct_on() && !blend && (!g_in_car_render || (cars_direct && !glass_car));
    // Stage 8 of the user's plan (2026-12-12, the cars as objects): a car's opaque strips in the players' views, the mirror's and the
    // reflections' are the card's, an object and its jobs as the world's models are (obj_car_emit); its alpha strips (the glass, the
    // tyres' blur) and the strips the registry keeps out (a side mirror's glass: keep) go on as before. HP2_OBJCARS=0: all as before.
    const u32 *car_keep = nullptr;
    bool car_obj = false;
    if (g_in_car_render && g_obj_frame && objcars_on() && g_model_now == self && pc_racing() &&
        (target_id == 1 || target_id == 2 || (target_id >= 7 && target_id <= 13))) {
        if (blend) {
            g_frame.obj_stats.car_stream[0]++;
        } else if (!alpha_only && direct_on() && cars_direct) {
            const int why = obj_car_emit(c, solid, local_world, light_context, mask, target_id, cur_view, default_material, gp, &car_keep);
            car_obj = why == 0;
            if (why >= 2 && why <= 5) g_frame.obj_stats.car_stream[why - 1]++;
        }
    }
    DirectRun out = {};
    u32 out_list = 0, out_parameter = 0;
    const auto hand_out = [&] {
        if (!out.strips) return;
        if (rs_add_run(gp, out_list, (u32)g_runs.size(), out.strips, out_parameter)) {
            g_runs.push_back(out);
            g_added_strips += out.strips;
            g_direct_strips += out.strips;
            g_direct_runs++;
        } else {                            // no room for the node: a node a strip, which says so the game's way
            for (u32 i = 0; i < out.strips; i++) rs_add_data(gp, out_list, EDMA_STRIP, g_run_strips[out.strip0 + i].data, g_run_strips[out.strip0 + i].qwords, out_parameter);
            g_run_strips.resize(out.strip0);
            g_run_ranges.resize(out.range0);
        }
        out = {};
    };
    while (strip) {
        const u32 info = LW(textures + ((u32)(s32)(s8)LB(strip) << 3) + 4);
        const u32 data = LW(strip + 8);
        const u32 strip_flags = LH(strip + 14), qwords = LH(strip + 12);
        const u32 left = (u32)LH(run + 6) - 1;
        const bool alpha = (s8)LB(info + 77) != 0;
        const u32 tex_bit = (s8)LB(info + 116) ? 4 : 0;
        const u32 pass = LH(run + 4);
        SH(run + 6, (u16)left);
        u32 next;
        if (left & 0xffff) {
            next = strip + 64;
        } else {
            run += 8;
            next = LW(run);
        }
        if (direct && next) __builtin_prefetch(strip_seen(LW(next + 8)));       // the next strip's line of the table by address
        bool draw = !(strip_flags & 1024);
        if (opaque_off && alpha) draw = false;
        if (alpha_only && !alpha) draw = false;
        if (car_obj && !alpha && draw) {    // (stage 8) the card's, unless the registry keeps it out
            const u32 i = (strip - LW(solid + 176)) >> 6;
            if (!car_keep || !(car_keep[i >> 5] >> (i & 31) & 1)) draw = false;
        }
        if (draw) {
            u32 active = LW(info + 152);
            if (!active || alpha) hand_out();
            if (!active) {
                g_rs_made++;
                rs_arg(c, 4, info);
                c.r[31].d[0] = 0x10df6c;
                F_00104df0(c);
                active = c.r[2].w[0];
            }
            u32 list = active + list_off;
            if (alpha) {
                c.r[31].d[0] = 0x10df84;
                F_00105158(c);
                const u32 key = c.r[2].w[0];
                if (key) {
                    g_rs_alpha++;
                    rs_arg(c, 4, sp);
                    rs_arg(c, 5, strip + 16);
                    rs_arg(c, 6, strip + 32);
                    rs_arg(c, 7, local_world);
                    rs_arg(c, 8, view_matrix);
                    c.r[31].d[0] = 0x10dfa4;
                    F_0010cbf8(c);
                    const u32 tail = LW(alpha_list + 4), keys = LW(alpha_list + 8), depth = LW(sp);
                    SW(tail, key);
                    SW(key + 12, depth);
                    SW(alpha_list + 8, keys + 1);
                    list = LW(key + 4);
                    SW(key + 8, active);
                    SW(key, 0);
                    SW(alpha_list + 4, key);
                } else {
                    g_rs_no_key++;
                    list = 0;
                }
            }
            if (list) {
                if (out.strips && list != out_list) hand_out();
                if (active != last_active || alpha) {
                    if (out.strips && (LW(list + 16) != local_world || (light_context && LW(list + 12) != light_context))) hand_out();
                    rs_set(gp, list, 16, 0x2c85f0, local_world, EDMA_SET_LOCAL_WORLD, 4, 840);
                    if (light_context) rs_set(gp, list, 12, 0x2c85e0, light_context, EDMA_LIGHTCONTEXT, 18, 860);
                    last_active = active;
                }
                u32 material = default_material;
                if (const u32 materials = LW(solid + 188)) {
                    const s32 index = (s8)LB(strip + 31);
                    if (index >= 0 && index < (s32)(s16)LH(solid + 174)) material = LW(materials + ((u32)index << 3) + 4);
                }
                if (out.strips && LW(list + 8) != material) hand_out();
                rs_set(gp, list, 8, 0x2c85d0, material, EDMA_LIGHTMATERIAL, 4, 852);
                const u32 parameter = (strip_flags | tex_bit | (pass == 1 ? 512 : 0)) & ~mask;
                if (blend) {
                    // a copy of the strip in the frame's memory, blended there
                    const u32 bytes = qwords << 4, pos = LW(gp - 19388), end = LW(gp - 19384), top = pos + bytes;
                    if ((u64)(s64)(s32)top < (u64)(s64)(s32)end) {
                        g_rs_blend++;
                        SW(gp - 19388, top);
                        rs_arg(c, 4, pos);
                        rs_arg(c, 5, data);
                        rs_arg(c, 6, bytes);
                        c.r[31].d[0] = 0x10e0cc;
                        F_00250288(c);
                        rs_arg(c, 4, solid);
                        rs_arg(c, 5, strip);
                        rs_arg(c, 6, pos);
                        rs_arg(c, 7, blend);
                        c.r[31].d[0] = 0x10e0e0;
                        F_0010d778(c);
                        rs_add_data(gp, list, EDMA_STRIP, pos, qwords, parameter);
                    } else {
                        const u32 failed = LW(gp - 19368);
                        SW(gp - 19372, 1);
                        SW(gp - 19368, failed + bytes);
                    }
                } else if (direct && !alpha) {
                    const StripSeen *seen = strip_seen(data);
                    const u64 stamp = memwatch_stamp(data, qwords * 16);
                    if (seen->fast && seen->data == data && seen->qwords == qwords && seen->generation == g_strip_generation && seen->stamp == stamp) {
                        if (out.strips && (out_parameter != parameter || out.strips >= 60000)) hand_out();
                        if (!out.strips) {
                            out.range0 = (u32)g_run_ranges.size();
                            out.strip0 = (u32)g_run_strips.size();
                            out.generation = g_strip_generation;
                            out_list = list;
                            out_parameter = parameter;
                        }
                        const CachedStrip &at = seen->strip;
                        if (out.ranges && g_run_ranges.back().first + g_run_ranges.back().count == at.base) {
                            g_run_ranges.back().count += at.count;
                        } else {
                            g_run_ranges.push_back({at.base, at.count});
                            out.ranges++;
                        }
                        g_run_strips.push_back({data, qwords});
                        out.strips++;
                        out.tris += at.count;
                        out.verts += at.n;
                        out.min_a = std::min(out.min_a, at.min_a);
                        out.sum += (stamp >> 32) + (u32)stamp;
                    } else {
                        hand_out();
                        rs_add_data(gp, list, EDMA_STRIP, data, qwords, parameter);
                    }
                } else {
                    rs_add_data(gp, list, EDMA_STRIP, data, qwords, parameter);
                }
            }
        }
        strip = next;
        count++;
        if ((s32)count > 999998) break;
    }
    hand_out();
    rs_arg(c, 29, sp + 256);
    c.r[31].d[0] = ra;
    rs_arg(c, 2, count);
}

// Both on the same memory: the game's first, then everything put back and the port's, and the two outcomes compared, the game's 32 MB
// and the PC's memory past them whole. The dead stack below the frame is the one thing that may differ (the callees save other
// registers there). The game goes on with its own outcome.
extern bool g_eie;
static void render_strips_check(Ctx &c, void (*orig)(Ctx &))
{
    static std::vector<u8> before, after;
    static u8 spr_before[0x4000], spr_after[0x4000];
    static u64 checks, bad;
    const size_t total = 0x02000000 + (size_t)g_ext_size;
    before.resize(total);
    after.resize(total);
    const Ctx c0 = c;
    const u32 strips0 = g_added_strips, sp = c.r[29].w[0];
    const bool eie = g_eie;
    g_eie = false;                          // no interrupt's handler in between: it would be in one outcome and not the other
    memcpy(before.data(), g_ram, total);
    memcpy(spr_before, g_spr, sizeof spr_before);
    orig(c);
    const Ctx c1 = c;
    memcpy(after.data(), g_ram, total);
    memcpy(spr_after, g_spr, sizeof spr_after);
    memcpy(g_ram, before.data(), total);
    memcpy(g_spr, spr_before, sizeof spr_before);
    c = c0;
    g_added_strips = strips0;
    render_strips_native(c);
    checks++;
    // the stack's dead part: below the caller's sp, wherever the stack is
    const u8 *stack = host(sp);
    auto dead = [&](const u8 *p) { return stack && p < stack && p >= stack - 0x1800; };
    u32 differ = 0;
    auto compare = [&](const u8 *mine, const u8 *game, size_t n, u32 guest, const char *name) {
        if (!memcmp(mine, game, n)) return;
        for (size_t i = 0; i < n; i += 4) {
            if (!memcmp(mine + i, game + i, 4) || dead(mine + i)) continue;
            if (differ++ < 8) {
                u32 a, b;
                memcpy(&a, mine + i, 4), memcpy(&b, game + i, 4);
                fprintf(g_hle_log, "rscheck: %s %08x: the port's %08x, the game's %08x\n", name, guest + (u32)i, a, b);
            }
        }
    };
    compare(g_ram, after.data(), total, 0, "memory");
    compare(g_spr, spr_after, sizeof spr_after, 0x70000000, "scratchpad");
    bool regs = c.r[2].d[0] == c1.r[2].d[0];
    for (int r : {16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30, 31}) regs = regs && c.r[r].d[0] == c1.r[r].d[0];
    if (!regs) {
        differ++;
        fprintf(g_hle_log, "rscheck: registers: the port's count %08x sp %08x, the game's %08x %08x\n", c.r[2].w[0], c.r[29].w[0], c1.r[2].w[0], c1.r[29].w[0]);
    }
    if (differ) bad++;
    if (differ || checks % 50 == 0)
        fprintf(g_hle_log, "rscheck: %llu calls compared, %llu not the same (this one: %u words, %u strips); so far %llu alpha strips, %llu blended, "
                           "%llu textures' lists made, %llu calls with replaced textures, %llu without a key\n",
                (unsigned long long)checks, (unsigned long long)bad, differ, c1.r[2].w[0], (unsigned long long)g_rs_alpha, (unsigned long long)g_rs_blend,
                (unsigned long long)g_rs_made, (unsigned long long)g_rs_replaced, (unsigned long long)g_rs_no_key),
            fflush(g_hle_log);
    memcpy(g_ram, after.data(), total);
    memcpy(g_spr, spr_after, sizeof spr_after);
    c = c1;
    g_eie = eie;
}

void HOOK_RenderStrips__6eModelP8bMatrix4P13eLightContextUiT1(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NORSNATIVE") != nullptr;
    static const int check = getenv("HP2_RSCHECK") ? atoi(getenv("HP2_RSCHECK")) : 0;
    if (off) {
        orig(c);
        return;
    }
    if (check > 0) {
        static u64 calls;
        if (++calls % (u64)check == 0) {
            render_strips_check(c, orig);
            return;
        }
    }
    Phase timed(PH_STRIPS);
    render_strips_native(c);
}

void HOOK_CreateViewMatricies__FP5eViewP8bMatrix4T1T1T1T1T1fff(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    u32 view = c.r[4].w[0], target = view ? LW(view + 48) : 0, id = target ? LW(target) : 99;
    // The mirror's far plane. Its camera has 192 m (RearViewMirrorCameraMover::Update, 0x1590e4: near 0.75, far 192), the players' have
    // 10000, so the mirror lost everything past 192 m to the frustum whatever its size, and the draw distance changed nothing in it. The
    // far plane goes with the setting: the function's own farz (f13), which overrides the camera's when it is not 0. Camera: FarZ +128.
    if (g_cfg.draw_distance != 100 && view && LW(view) == 3 && c.f[13].u << 1 == 0 && LW(view + 56)) {
        float far_z;
        memcpy(&far_z, host(LW(view + 56) + 128), 4);
        far_z = far_z * (float)g_cfg.draw_distance / 100.0f;
        if (far_z > 0 && far_z < 10000.0f) memcpy(&c.f[13].u, &far_z, 4);
    }
    float f = native_narrow();
    if (g_carsel_now) {                     // (which views the showroom has: said once, for the pilot's first look)
        static u32 told;
        if (!(told & (1u << (id & 31)))) {
            told |= 1u << (id & 31);
            fprintf(g_hle_log, "native: the car select screen draws a view of target %u%s%c", id, id <= 2 && f < 1 ? ", widened" : "", 10);
        }
    }
    // Every frame shown wide (g_frame.wide), not the race and the car select alone: the event tree's reward previews (tCarModelViewer,
    // view 1, the showroom's; the track's mini model) on the wide menus were made for 4:3 and stretched across the wide picture (the
    // user, 2026-12-11, issue 75: "the car shown is stretched"; his choice of the two ways: the camera wider, not a 4:3 box).
    // Widened, the model keeps its place and size of the 4:3 block's middle and its shape; the view sees more at the sides.
    if (f >= 1 || id > 2 || !g_frame.wide) {
        orig(c);
        return;
    }
    u32 width = LW(target + 0x1c);
    float aspect;
    memcpy(&aspect, host(target + 0x58), 4);
    float narrowed = aspect * f;
    SW(target + 0x1c, (u32)((float)width / f + 0.5f));
    memcpy(host(target + 0x58), &narrowed, 4);
    orig(c);
    SW(target + 0x1c, width);
    memcpy(host(target + 0x58), &aspect, 4);
}

// The race's frame rate. eDisplayFrame holds a race to two vertical blanks a frame while the word at gp-25272 is set, and nothing else reads
// that word. Everything else goes by the time a frame took, from 1/60 s up (PrepareRealTimestep), so 0 there is a race at 60.
static void set_frame_rate(Ctx &c)
{
    static const u32 retail = LW(c.r[28].w[0] - 25272);
    SW(c.r[28].w[0] - 25272, pc_world_rate() > 30 ? 0 : retail);
}

// HP2_SPEEDTRACE=<m/s>: the frames around a car passing that speed. Car: Position +96, Velocity +112, wheels down +956, ForwardSpeed +960, gear +968, throttle +972, rpm +976
static void speed_trace(Ctx &c, u32 world, int n, float step, float wt)
{
    static const char *env = getenv("HP2_SPEEDTRACE");
    if (!env) return;
    static const float limit = (float)atof(env);
    struct Row { float wt, step, v, vx, vy, vz, z, thr, rpm; int wheels, gear; };
    enum { BEFORE = 45, AFTER = 45 };
    static Row ring[14][BEFORE];
    static u32 at[14];
    static int after[14], events;
    static float prev[14];
    const auto f = [](u32 a) { float x; memcpy(&x, host(a), 4); return x; };
    for (int i = 0; i < n; i++) {
        const u32 car = LW(world + 44 + i * 4);
        if (!car) continue;
        Row r{wt, step, f(car + 960), f(car + 112), f(car + 116), f(car + 120), f(car + 104), f(car + 972), f(car + 976), (int)LW(car + 956), (int)LW(car + 968)};
        const auto print = [&](const Row &x, char tag) {
            fprintf(stderr, "trace %d %c w %.3f dt %.4f v %.1f vel %.1f %.1f %.1f z %.1f thr %.2f rpm %.0f gear %d wheels %d\n", i, tag, x.wt, x.step, x.v, x.vx, x.vy, x.vz, x.z, x.thr, x.rpm, x.gear, x.wheels);
        };
        if (after[i] > 0) {
            print(r, '+');
            after[i]--;
        } else if (r.v > limit && prev[i] <= limit && events < 300) {
            events++;
            after[i] = AFTER;
            for (u32 k = 0; k < BEFORE; k++) print(ring[i][(at[i] + k) % BEFORE], '-');
            print(r, '*');
        }
        ring[i][at[i]++ % BEFORE] = r;
        prev[i] = r.v;
    }
}

// HP2_SPEEDLOG=1: every car once a second, for comparing frame rates: the distance it has gone, its top speed, its sharpest change of speed,
// and any speed that is not a number. World's table: count +28, cars +44; a car's ForwardSpeed +960 (tPursuit::GetSpeedMPHOrKPH)
bool stall_world(unsigned &clock_bits, unsigned &paused, unsigned &slow)
{
    if (!g_pc_ctx || !pc_racing() || pc_input_mode() != 2 || pc_race_menu() || pc_replay_playing()) return false;
    const u32 gp = g_pc_ctx->r[28].w[0], rm = LW(gp - 22440);
    clock_bits = LW(gp - 19572);            // WorldTimeSeconds
    paused = rm ? LW(rm + 16) : 0, slow = rm ? LW(rm + 20) : 0;
    return true;
}

static void speed_log(Ctx &c)
{
    static const bool on = getenv("HP2_SPEEDLOG") != nullptr;
    if (!on || !pc_racing()) return;
    const u32 gp = c.r[28].w[0], world = LW(gp - 22120);
    if (!world) return;
    const int n = (int)LW(world + 28);
    if (n <= 0 || n > 14) return;
    struct Track { u32 car; float last, dist, top, jolt; u32 bad; };
    static Track t[14];
    u32 ue = LW(gp - 19596);
    float step;
    memcpy(&step, &ue, 4);
    // paused, the step goes on but the world does not
    u32 uw = LW(gp - 19572);
    float wt;
    memcpy(&wt, &uw, 4);
    static float last_wt;
    const bool moved = wt != last_wt;
    last_wt = wt;
    if (moved) speed_trace(c, world, n, step, wt);
    // HP2_FORCEFINISH=<world seconds>: the player's car finishes there, second, as the game's debug menu does it (Race +1608 the place, +1612 the player)
    static const char *finish = getenv("HP2_FORCEFINISH");
    static bool finished;
    if (finish && !finished && wt > (float)atof(finish) && wt < (float)atof(finish) + 2 && LW(gp - 22272)) {   // not the last race's clock, before this one's starts
        finished = true;
        SW(LW(gp - 22272) + 1608, 2);
        SW(LW(gp - 22272) + 1612, 0);
        fprintf(stderr, "speedlog: forced finish at world %.2f\n", wt);
    }
    for (int i = 0; i < n; i++) {
        const u32 car = LW(world + 44 + i * 4);
        if (!car) continue;
        Track &k = t[i];
        if (k.car != car) k = {car, 0, 0, 0, 0, 0};
        float v;
        memcpy(&v, host(car + 960), 4);
        if (v != v || v > 1e6f || v < -1e6f) {
            k.bad++;
            continue;
        }
        const float a = v < 0 ? -v : v;
        if (moved) k.dist += a * step;
        if (a > k.top) k.top = a;
        if (step > 0) {
            const float d = (v - k.last) / step, j = d < 0 ? -d : d;
            if (j > k.jolt) k.jolt = j;
        }
        k.last = v;
    }
    static u32 last_real;
    const u32 real = LW(gp - 19608);
    if (real - last_real < 4000) return;        // RealTimer: 1/4000 s
    last_real = real;
    // ReplayManager (gp-22440): +0 it plays back, +16 paused, +20 slow motion (World::GetTimestep)
    const u32 rm = LW(gp - 22440);
    float boost[14] = {};
    int mover[14] = {};
    for (int i = 0; i < n; i++)
        if (const u32 car = LW(world + 44 + i * 4)) {
            memcpy(&boost[i], host(car + 992), 4);
            const u32 m = LW(car + 48), vt = m ? LW(m + 4) : 0;     // the mover: 1 the belt, 2 real physics, 3 mellow
            mover[i] = vt == 0x2bb090 ? 1 : vt == 0x2aeac8 ? 2 : vt == 0x2bc730 ? 3 : 0;
        }
    fprintf(stderr, "speedlog: fps %d replay %u paused %u slow %u real %.2f world %.2f step %.4f n %d", g_cfg.frame_rate, rm ? LW(rm) : 0, rm ? LW(rm + 16) : 0, rm ? LW(rm + 20) : 0,
            real / 4000.0, wt, step, n);
    for (int i = 0; i < n; i++) fprintf(stderr, " | %.0f %.1f %.1f %.0f %u %.2f %d", t[i].dist, t[i].last, t[i].top, t[i].jolt, t[i].bad, boost[i], mover[i]);
    fprintf(stderr, "\n");
    // the player's speed over the driving line's, the term of the catch-up (Player +160 its Average, +8 the value; +168 the peak)
    if (const u32 p = LW(gp - 20936)) {
        const u32 avg = LW(p + 160);
        float ratio = 0, peak = 0;
        if (avg) memcpy(&ratio, host(avg + 8), 4);
        memcpy(&peak, host(p + 168), 4);
        fprintf(stderr, "speedratio: world %.2f ratio %.3f peak %.3f\n", wt, ratio, peak);
    }
    // the race as the game counts it (Race: count +24, pRacingCars +1572; RacingCar: car +0, position +10, finished +12, lap +20)
    if (const u32 race = LW(gp - 22272)) {
        fprintf(stderr, "speedrace: world %.2f", wt);
        for (int i = 0; i < (int)LW(race + 24) && i < 8; i++) {
            const u32 rc = LW(race + 1572 + i * 4);
            if (!rc) continue;
            float lap;
            memcpy(&lap, host(rc + 20), 4);
            int index = -1;
            for (int k = 0; k < n; k++)
                if (LW(world + 44 + k * 4) == LW(rc)) index = k;
            fprintf(stderr, " | %d pos %d lap %.3f done %d", index, (int)(s8)LB(rc + 10), lap, (int)(s8)LB(rc + 12));
        }
        fprintf(stderr, "\n");
    }
}

// The racers think in turn: WorldLoopCounter % 8 is the place in the world's table of the one whose turn it is (AICarController::Think, ai-car-controller.md).
// So a racer thinks every 8 frames, every 0.27 s at the 30 frames the game was made for. A racer far from the players rides a BeltMover, which each think
// starts again from the car's speed and gains speed by it. At 60 frames there are twice the thinks. Keep the 30 turns a second, by the world's clock,
// whatever the frame rate. Think alone sees the counter so made; the collisions and the replay use the real one.
static s32 g_think_seen = -1;               // the world's loop the count below was last made in
static s64 g_think_tick, g_think_prev;      // the clock in thirtieths of a second at that loop, and at the one before
long long native_think_state() { return g_think_tick; }
// the world's clock in thirtieths of a second at this loop of the world, and at the loop before: made once a loop, by whichever
// thinker asks first (HOOK_Think__15AICarControllerf has why it is kept and how a replay gets it back)
static void think_ticks(u32 gp, s64 &tick, s64 &prev)
{
    const s32 real = (s32)LW(gp - 19552);
    u32 uw = LW(gp - 19572);
    float wt;
    memcpy(&wt, &uw, 4);
    if (real != g_think_seen) {
        g_think_seen = real;
        g_think_prev = g_think_tick;
        g_think_tick = (s64)(wt * 30.0f);
    }
    tick = g_think_tick, prev = g_think_prev;
}
void native_think_restore(long long tick)
{
    g_think_tick = tick;
    g_think_seen = -1;                      // the next think makes the count anew from it, as the one after the snapshot did
}

// The player's steering at 60 frames. RealDriver::DoSteering moves the steering toward the stick by 9 a second times a factor that
// falls with the car's speed (1 down to 0.34), times the step, but never by less than 0.173 a step (the float at gp-31548, which
// nothing else reads). At the PS2's 30 steps a second that least step matters only above some 300 km/h; at 60 the steps are half as
// long and it is always the larger, so the steering turned in faster than made, by 15 % at low speed and 80 % at 250 km/h, the same
// at every speed. Here the least step is as long as the step is against a thirtieth of a second, which gives the same turn a second
// as at 30. Only at 60 frames and never for the attract demo (a PS2 recording); at 30 the function runs untouched.
// The zones: the game itself slows or stops the world's time for a moment (World::SetTimeScale, 0x14d620: the scale, for how long, and
// what to call then) when Player::RequestZone (0x177c88) grants one, asked by the player's buttons (Zone Freeze, Zone Zoom) or by the
// race (a spike belt, a warhead, the pursuit's logic, the player's own state). With the picture standing for half a second now and
// then in a race, the world standing while frames and sound go on, these are what the log is asked: each zone granted and each
// change of the time's scale, with the address it was asked from.
void HOOK_RequestZone__6Playeribbb(Ctx &c, void (*orig)(Ctx &))
{
    const u32 kind = c.r[5].w[0], f0 = c.r[6].w[0], f1 = c.r[7].w[0], f2 = c.r[8].w[0], from = c.r[31].w[0];
    orig(c);
    static int told;
    if (c.r[2].w[0] && told < 400) told++, fprintf(stderr, "zone: kind %u granted (%u %u %u), asked from %08x\n", kind, f0, f1, f2, from);
}

void HOOK_SetTimeScale__5WorldffPFi_vi(Ctx &c, void (*orig)(Ctx &))
{
    static int told;
    if (told < 400) told++, fprintf(stderr, "zone: the world's time at %.2f for %.2f s, asked from %08x\n", c.f[12].f, c.f[13].f, c.r[31].w[0]);
    orig(c);
}

// The second thing that goes by the step and not by the time is the car's own steering scale (CarTypeInfo +768: 0.8 to 1.25, 1.0 for
// some; the cars' table is chunk 0x34600 of GLOBALB.BUN). DoSteering keeps the wheel's angle as a word (RealDriver +528) WITH the
// scale in it, and starts each step by reading it back as a part of the lock WITHOUT the scale. So every step pushes the steering
// out by the scale (above 1: toward the lock; below 1: back toward the middle) before it moves it toward the stick, and what a
// second of driving gives depends on how many steps it had. At 60 a car of scale 1.25 let go at speed returns to the middle up to
// twice as slowly and above some 260 km/h does not return at all (each step's push is as large as the step back); a car of 0.8
// never reaches its full lock. At 30 the same push comes half as often, and that is how the cars were tuned. So at 60 the word is
// handed to every second step with the scale taken out (the steps of the world's count that are odd, a count that replays keep):
// the push comes 30 times a second again. A step with the scale taken out and the half-size step toward the stick are together
// what one step of the PS2 is. HP2_NOSTEERSCALE=1: without this part.
static void steer_step_60(Ctx &c, void (*orig)(Ctx &), bool second, bool with_scale)
{
    const u32 gp = c.r[28].w[0], driver = c.r[4].w[0];
    const u32 at = gp - 31548, was = LW(at);
    float least;
    memcpy(&least, &was, 4);
    const float scaled = least * (c.f[12].f * 30.0f);
    if (scaled < least) {
        u32 w;
        memcpy(&w, &scaled, 4);
        SW(at, w);
    }
    static bool told;
    if (!told && scaled < least) {
        told = true;
        fprintf(stderr, "steering: 60 frames, the least step %.4f for a step of %.5f s (%.4f at 30 frames)\n", scaled, c.f[12].f, least);
    }
    if (second && with_scale) {
        const u32 car = LW(driver + 560), info = car ? LW(car + 12) : 0;
        if (info) {
            const u32 bits = LW(info + 768);
            float scale;
            memcpy(&scale, &bits, 4);
            if (scale > 0.1f && scale < 10.0f && scale != 1.0f) {
                const int word = (s16)LH(driver + 528);
                SH(driver + 528, (u16)(s16)((float)word / scale));
                static bool told_scale;
                if (!told_scale) {
                    told_scale = true;
                    fprintf(stderr, "steering: 60 frames, the car's steering scale %.2f is fed back on every second step only\n", scale);
                }
            }
        }
    }
    orig(c);
    SW(at, was);
}

// HP2_STEERTEST=1: at the first step of a player's steering, the game's own function run over manoeuvres of two seconds for every
// steering scale the table of cars has (CarTypeInfo, 64 of 1376 bytes at gp-20616), at 36 to 360 km/h, going straight and sliding
// 20 degrees either way (the countersteering's branch): at 30 steps, at 60 with the least step alone (as it was), and at 60 with the
// scale's part too. For each scale the log gets how far the wheel at 60 was from the wheel at 30 (the worst and the mean of all
// thirtieths of a second, in parts of the lock) and in how many runs the wheel let go did not come back. HP2_STEERTEST=2: each run's
// line as well. Everything touched is put back.
static float steer_move(int move, float t)
{
    switch (move) {
    case 0: return t < 1.0f ? 1.0f : 0.0f;                              // full lock for a second, let go
    case 1: return t < 0.6f ? 1.0f : t < 1.2f ? -1.0f : 0.0f;           // one way, the other, let go
    case 2: return t < 1.4f && (int)(t / 0.2f) % 2 == 0 ? -1.0f : 0.0f; // taps of a fifth of a second, the other way
    case 3: return t < 1.0f ? 0.5f : 0.0f;                              // half a stick
    default: return t < 1.0f ? t : t < 1.5f ? 1.0f - (t - 1.0f) * 2.0f : 0.0f;     // a stick pushed slowly over and back
    }
}

static void steer_selftest(Ctx &c, void (*orig)(Ctx &))
{
    static const bool lines = atoi(getenv("HP2_STEERTEST")) >= 2;
    const Ctx saved = c;
    const u32 gp = c.r[28].w[0], driver = c.r[4].w[0], car = LW(driver + 560), info = car ? LW(car + 12) : 0, table = LW(gp - 20616);
    if (!info || !table) return;
    const u16 word0 = LH(driver + 528);
    const u32 counter0 = LW(driver + 584), stick0 = LW(driver + 596), speed0 = LW(car + 960), scale0 = LW(info + 768), weight0 = LW(gp - 22528);
    u8 velocity0[16];
    memcpy(velocity0, host(car + 112), 16);
    auto put = [](u32 a, float f) {
        u32 w;
        memcpy(&w, &f, 4);
        SW(a, w);
    };
    auto get = [](u32 a) {
        const u32 w = LW(a);
        float f;
        memcpy(&f, &w, 4);
        return f;
    };
    // the scales the cars have
    std::vector<float> scales;
    for (int i = 0; i < 64; i++) {
        const float sc = get(table + (u32)i * 1376 + 768);
        if (sc > 0.1f && sc < 10.0f && std::find(scales.begin(), scales.end(), sc) == scales.end()) scales.push_back(sc);
    }
    std::sort(scales.begin(), scales.end());
    // a velocity that is a slide of some 20 degrees either way: found by asking the game's own CarState::GetYawAlways (0x1c08d0)
    float slide[3][2] = {{0, 0}, {0, 0}, {0, 0}};
    float found[3] = {0, 0, 0};
    put(car + 960, 50.0f);
    for (int deg = 0; deg < 360; deg++) {
        const float vx = cosf(deg * 0.0174533f), vy = sinf(deg * 0.0174533f);
        put(car + 112, vx * 50.0f), put(car + 116, vy * 50.0f), put(car + 120, 0.0f), put(car + 124, 0.0f);
        c = saved;
        c.r[4].d[0] = car + 64;
        ps2_call(c, 0x1c08d0);
        const float yaw = c.f[0].f * 57.29578f;
        for (int k = 1; k < 3; k++) {
            const float want = k == 1 ? 20.0f : -20.0f;
            if (found[k] == 0 || fabsf(yaw - want) < fabsf(found[k] - want)) found[k] = yaw, slide[k][0] = vx, slide[k][1] = vy;
        }
    }
    fprintf(stderr, "steertest: %d scales in the table; the slides found are %.1f and %.1f degrees\n", (int)scales.size(), found[1], found[2]);
    struct Sum {
        double worst[2] = {0, 0}, mean[2] = {0, 0};
        int n = 0, stuck[3] = {0, 0, 0}, runs = 0;
        float worst_speed[2] = {0, 0};
        int worst_move[2] = {0, 0}, worst_slide[2] = {0, 0};
    };
    for (float scale : scales) {
        Sum sum;
        for (int k = 0; k < 3; k++)
            for (int sp = 10; sp <= 100; sp += 10)
                for (int move = 0; move < 5; move++) {
                    float series[3][60];
                    for (int mode = 0; mode < 3; mode++) {      // 30; 60 with the least step; 60 with the scale's part too
                        const int fps = mode ? 60 : 30;
                        SH(driver + 528, 0);
                        SW(driver + 584, 0);
                        put(car + 112, slide[k][0] * sp), put(car + 116, slide[k][1] * sp), put(car + 120, 0.0f), put(car + 124, 0.0f);
                        put(car + 960, (float)sp);
                        put(info + 768, scale);
                        for (int step = 0; step < fps * 2; step++) {
                            put(driver + 596, steer_move(move, (step + 0.001f) / fps));
                            c = saved;
                            c.f[12].f = 1.0f / fps;
                            if (mode == 0) orig(c);
                            else steer_step_60(c, orig, (step & 1) != 0, mode == 2);
                            if (fps == 30 || (step & 1)) series[mode][fps == 30 ? step : step / 2] = (s16)LH(driver + 528) * (360.0f / 65536.0f);
                        }
                    }
                    float lock = 0.01f;
                    for (float v : series[0]) lock = std::max(lock, fabsf(v));
                    sum.runs++;
                    for (int mode = 0; mode < 3; mode++)
                        if (fabsf(series[mode][59]) > 0.1f * lock) sum.stuck[mode]++;
                    for (int m = 0; m < 2; m++) {
                        double w = 0;
                        for (int i = 0; i < 60; i++) {
                            const double diff = fabs(series[m + 1][i] - series[0][i]) / lock;
                            w = std::max(w, diff);
                            sum.mean[m] += diff;
                        }
                        if (w > sum.worst[m]) sum.worst[m] = w, sum.worst_speed[m] = (float)sp, sum.worst_move[m] = move, sum.worst_slide[m] = k;
                    }
                    sum.n += 60;
                    if (lines) {
                        fprintf(stderr, "steertest: run scale %.2f slide %d speed %d move %d lock %.2f |", scale, k, sp, move, lock);
                        for (int mode = 0; mode < 3; mode++) {
                            fprintf(stderr, " [%s]", mode == 0 ? "30" : mode == 1 ? "60" : "60fix");
                            for (int i = 0; i < 60; i += 1) fprintf(stderr, " %.2f", series[mode][i]);
                        }
                        fprintf(stderr, "\n");
                    }
                }
        fprintf(stderr,
                "steertest: scale %.2f, %d runs | 60 as it was: worst %.0f%% of the lock (at %.0f km/h, move %d, slide %d), mean %.1f%%, not back in %d | "
                "60 with the scale's part: worst %.0f%% (at %.0f km/h, move %d, slide %d), mean %.1f%%, not back in %d | at 30 not back in %d\n",
                scale, sum.runs, sum.worst[0] * 100, sum.worst_speed[0] * 3.6f, sum.worst_move[0], sum.worst_slide[0], sum.mean[0] / sum.n * 100, sum.stuck[1],
                sum.worst[1] * 100, sum.worst_speed[1] * 3.6f, sum.worst_move[1], sum.worst_slide[1], sum.mean[1] / sum.n * 100, sum.stuck[2], sum.stuck[0]);
    }
    SH(driver + 528, word0);
    SW(driver + 584, counter0);
    SW(driver + 596, stick0);
    SW(car + 960, speed0);
    SW(info + 768, scale0);
    SW(gp - 22528, weight0);
    memcpy(host(car + 112), velocity0, 16);
    c = saved;
}

// TEMP HP2_FORCECAR=<type>: every car of a race is that type (a number of the cars' table: 4 the Crown Victoria, 13 the TS50, 47 the
// Murcielago), with its first skin. For driving one car at 30 and at 60 frames by the same hands (HP2_TURNTEST).
void HOOK_BuildRideInfo__18FrontendPlayerInfoP8RideInfo7CarTypeUii(Ctx &c, void (*orig)(Ctx &))
{
    static const char *force = getenv("HP2_FORCECAR");
    if (force) c.r[6].d[0] = (u32)atoi(force);
    orig(c);
}

// TEMP HP2_TRAFFICLOG=1 (the user, 2026-11-14: "traffic is sometimes off its lane toward the shoulder; is that a bug?"). After a
// traffic driver's Think: its action (AIAction::Type: 1 avoid cars, 5 just drive, 6 pull over, 7 get unstuck, 9 just got hit, 10
// accident recovery), its place across the route point it is at (to the right of the point's direction, metres: TrackRoutePoint::
// GetPosition's own sign) beside where its driving line is there (DrivingLineOffsets[line] / 256, DrivingLocation::GetLinePosition),
// and the road's two widths. TrafficDriver: +0 the Car, +504 its DrivingLocation (route, point, line), +532 its AIAction (+588 type).
// ---- the AI drivers' averages at more than 30 steps a second (2026-11-14; on at the user's word after the measurements) ----
// Average (0x18fbf0) is a ring of N samples: +0 N, +1 the next slot, +2 how many are in, +4 their sum, +8 their mean, +12 the
// floats. PidError (two of them: +0 the integral's, +16 the derivative's; +32 the value now, +36 before) records once a call
// (PidError::Record, 0x18ff30: the integral's ring gets step x the mean of the two values, the derivative's the change over the
// step), and PsychoDriver::Drive calls it every frame for the heading, the velocity's heading (15 and 5 samples each) and the speed
// (6 and 3). So a window is N frames: half a second and a sixth at the PS2's 30, half of that at 60, and the integral's share of
// the steering (its sum times a gain) is half what it was for the same error.
// The rings PsychoDriver's constructor makes get room for eight times their N here, with N kept in the pad byte (+3). A ring is
// N long times the world's steps a second over 30 (pc_world_rate: 2 N at 60 and at 120, the same time as N at 30); for the
// attract demo, a PS2's recording, N. A ring found at another length is made over from its newest samples. The length is in the
// game's snapshots of an Average (its DoSnapshot saves +0 and that many floats), so a replay keeps it. HP2_PIDFRAMES=1: N always,
// as the game has it. Measured (handoff.md): racers in the soft physics kept their line at 60 with a median 1.4 to 1.9 m off it
// against 0.7 to 1.1 at 30; with this 0.9 to 1.1.
void HOOK___7Averagei(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], n = c.r[5].w[0], ra = c.r[31].w[0];
    if (ra < 0x139760 || ra >= 0x1398c8 || n < 1 || n > 31) return orig(c);        // not PsychoDriver's
    c.r[5].d[0] = n * 8;
    orig(c);
    SB(self, (u8)n);
    SB(self + 3, (u8)n);
}

static void average_resize(u32 a, u32 want)
{
    const u32 slots = LB(a), cur = LB(a + 1), n = LB(a + 2), data = LW(a + 12), room = LB(a + 3) * 8u;
    if (!slots || !data || want > room) return;
    float old[256], kept[256];
    memcpy(old, host(data), slots * 4);
    u32 k = 0;
    const u32 take = n < want ? n : want;
    for (u32 i = 0; i < take; i++) {            // the newest `take`, oldest first: the newest is the slot before `cur`
        const u32 back = take - 1 - i;
        kept[k++] = old[(cur + slots * 2 - 1 - back) % slots];
    }
    float total = 0;
    for (u32 i = 0; i < k; i++) total += kept[i];
    memset(host(data), 0, room * 4);
    memcpy(host(data), kept, k * 4);
    const float mean = k ? total / (float)k : 0.0f;
    SB(a, (u8)want);
    SB(a + 1, (u8)(k % want));
    SB(a + 2, (u8)k);
    memcpy(host(a + 4), &total, 4);
    memcpy(host(a + 8), &mean, 4);
}

void HOOK_Record__8PidErrorff(Ctx &c, void (*orig)(Ctx &))
{
    static const bool by_frames = getenv("HP2_PIDFRAMES") != nullptr;
    const u32 self = c.r[4].w[0], rc = LW(c.r[28].w[0] - 22216);
    const u32 times = by_frames || (rc && LW(rc) == 9) ? 1u : (u32)std::min(std::max(pc_world_rate() / 30, 1), 8);
    for (u32 a : {self, self + 16}) {
        const u32 base = LB(a + 3);
        if (!base) continue;
        const u32 want = base * times;
        if (LB(a) != want) average_resize(a, want);
    }
    orig(c);
}

// TEMP HP2_TRAFFICLOG / HP2_AILOG: a thinker's car across its driving line (see HOOK_Think__13TrafficDriverf), every sixth frame
static void ai_line_log(Ctx &c, u32 driver, const char *who)
{
    if (g_frame_no % 6) return;
    const u32 car = LW(driver), loc = LW(driver + 504), action = LW(driver + 532);
    const u32 route = loc ? LW(loc) : 0, point = loc ? LW(loc + 4) : 0, line = loc ? LW(loc + 8) : 0;
    if (!car || !route || !point || line > 20) return;
    float pos[3], p[2], d[2], widths[2], v[3];
    memcpy(pos, host(car + 80), 12);
    memcpy(p, host(point), 8);
    memcpy(d, host(point + 12), 8);
    memcpy(widths, host(point + 24), 8);
    memcpy(v, host(car + 96), 12);
    const float across = (pos[0] - p[0]) * d[1] - (pos[1] - p[1]) * d[0], along = (pos[0] - p[0]) * d[0] + (pos[1] - p[1]) * d[1];
    const float authored = (float)(s16)LH(point + 48 + 2 * line) / 256.0f;
    fprintf(g_hle_log, "%s: frame %u t %.2f car %08x mode %u action %d%s route %d line %u across %.2f line's %.2f off %.2f widths %.1f %.1f along %.1f at %.1f %.1f%c", who, g_frame_no,
            (double)LW(c.r[28].w[0] - 19576) / 4000.0, car, LW(car + 36), action ? (int)LW(action + 588) : -1,
            action && LW(action + 588) == 6 ? (LW(action + 620) ? " to the edge" : " holding") : "", (int)(s16)LH(route + 10), line, across, authored, across - authored, widths[0],
            widths[1], along, pos[0], pos[1], 10);
}

void HOOK_Think__13TrafficDriverf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 driver = c.r[4].w[0];
    // The traffic's turn to think at 60 frames (2026-11-14, the user's word after the measurements in handoff.md, "Трафик"). A traffic
    // car (DriverInfo's class 3: car +20, class +8) thinks when WorldLoopCounter % 12 is odd and half of it is the car's place
    // among the traffic (the cars of World's table from +40 to +28, table at +44): once in 12 loops of the world, 0.4 s on the
    // PS2. At 60 frames the loops come twice as fast, the plan of points is made anew every 0.2 s, and the traffic keeps its line
    // worse: twice the time more than a metre off it (measured). So at 60 the turn goes by thirtieths of a second of the world's
    // clock, as the racers' does: the count the function sees is the car's own phase on the loop where its thirtieth comes, and
    // nobody's otherwise. The attract demo is a PS2's recording and thinks as it was made. HP2_TRAFFICFRAMES=1: by loops, as before.
    {
        const u32 gp = c.r[28].w[0], rc = LW(gp - 22216), car = LW(driver), info = car ? LW(car + 20) : 0;
        static const bool by_frames = getenv("HP2_TRAFFICFRAMES") != nullptr;
        int me = -1;
        if (pc_world_rate() > 30 && !(rc && LW(rc) == 9) && !by_frames && info && LW(info + 8) == 3) {
            const u32 world = LW(gp - 22120);
            const int from = (int)LW(world + 40), count = (int)LW(world + 28) - from;
            for (int i = 0; i < count && i < 6; i++)
                if (LW(world + 44 + (u32)(from + i) * 4) == car) me = i;
        }
        if (me < 0) {
            orig(c);
        } else {
            const s32 real = (s32)LW(gp - 19552);
            s64 tick, prev;
            think_ticks(gp, tick, prev);
            const int mine = me * 2 + 1;
            bool turn = false;
            if (tick < prev) turn = tick % 12 == mine;          // the clock went back: another race
            else if (tick - prev >= 12) turn = true;
            else
                for (s64 t = prev + 1; t <= tick; t++)
                    if (t % 12 == mine) turn = true;
            const int want = turn ? mine : 0;                   // an even phase is nobody's
            s32 fake = real - (((real % 12) - want + 12) % 12);
            if (fake < 0) fake += 12;
            SW(gp - 19552, (u32)fake);
            orig(c);
            SW(gp - 19552, (u32)real);
        }
    }
    static const bool on = getenv("HP2_TRAFFICLOG") != nullptr;
    if (on) ai_line_log(c, driver, "traffic");
}

// TEMP HP2_FORCETRACK=<n>: the quick race's track is that one, for the same road in two runs; the log says what was picked.
void HOOK_PickTrackNumberForExpressGame__Fv(Ctx &c, void (*orig)(Ctx &))
{
    static const char *force = getenv("HP2_FORCETRACK");
    orig(c);
    const u32 desc = c.r[2].w[0];
    fprintf(stderr, "quick race: track %d (and %d) picked%s\n", (int)LW(desc + 8), (int)LW(desc + 12), force ? ", another is forced" : "");
    if (force) {
        SW(desc + 8, (u32)atoi(force));
        if (const char *second = strchr(force, ',')) SW(desc + 12, (u32)atoi(second + 1));
    }
}

// TEMP HP2_TURNTEST=<m/s>: the port's own hands in a live race, by the world's clock and the car's speed, so that the same drive can
// be had at 30 and at 60 frames: full throttle from the moment the car is the player's; at that speed full left with the throttle
// kept, for 1.5 s; then nothing. native_turntest_pad gives the buttons (1 throttle, 2 left); the steering's hook writes the car's
// state after each of its steps while the test runs.
static int g_turn_phase;                // 0 before the speed, 1 turning, 2 done
static float g_turn_from;               // the world's time the turn began at

static float turn_fl(u32 a)
{
    const u32 w = LW(a);
    float f;
    memcpy(&f, &w, 4);
    return f;
}

int native_turntest_pad()
{
    static const char *want = getenv("HP2_TURNTEST");
    if (!want || !g_pc_ctx || !pc_car_input()) return 0;
    const u32 gp = g_pc_ctx->r[28].w[0], world = LW(gp - 22120), car = world ? LW(world + 44) : 0;
    if (!car) return 0;
    const float speed = turn_fl(car + 960), now = turn_fl(gp - 19572);
    if (g_turn_phase == 0 && speed >= (float)atof(want)) g_turn_phase = 1, g_turn_from = now;
    const char *hold = strchr(want, ',');           // HP2_TURNTEST=<m/s>,<seconds of the turn>
    if (g_turn_phase == 1 && now - g_turn_from >= (hold ? (float)atof(hold + 1) : 1.5f)) g_turn_phase = 2;
    return g_turn_phase == 0 ? 1 : g_turn_phase == 1 ? 3 : 0;
}

static void turntest_log(Ctx &c)
{
    static const bool on = getenv("HP2_TURNTEST") != nullptr;
    static int after;
    if (!on || !pc_car_input()) return;
    if (g_turn_phase == 2 && ++after > 60) return;
    const u32 gp = c.r[28].w[0], driver = c.r[4].w[0], car = LW(driver + 560);
    static bool named;
    if (!named) {
        named = true;
        const u32 info = LW(car + 12);
        fprintf(stderr, "turntest: the car is %s, steering scale %.2f, kind %u\n", (const char *)host(info), turn_fl(info + 768), LW(info + 1336));
    }
    Ctx yaw = c;
    yaw.r[4].d[0] = car + 64;
    ps2_call(yaw, 0x1c08d0);            // CarState::GetYawAlways: the slide's angle
    fprintf(stderr, "turntest: t %.4f phase %d since %.4f speed %.3f pos %.3f %.3f %.3f vel %.3f %.3f %.3f slip %.3f word %d stick %.2f step %.5f\n",
            turn_fl(gp - 19572), g_turn_phase, g_turn_phase ? turn_fl(gp - 19572) - g_turn_from : 0.0f, turn_fl(car + 960), turn_fl(car + 96), turn_fl(car + 100),
            turn_fl(car + 104), turn_fl(car + 112), turn_fl(car + 116), turn_fl(car + 120), yaw.f[0].f * 57.29578f, (int)(s16)LH(driver + 528), turn_fl(driver + 596),
            c.f[12].f);
}

static void steering_hook(Ctx &c, void (*orig)(Ctx &));

void HOOK_DoSteering__10RealDriverf12JoystickPort(Ctx &c, void (*orig)(Ctx &))
{
    const Ctx before = c;
    steering_hook(c, orig);
    Ctx at = before;
    turntest_log(at);
}

static void steering_hook(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], rc = LW(gp - 22216);
    static const bool off = getenv("HP2_NOSTEERFIX") != nullptr, scale_off = getenv("HP2_NOSTEERSCALE") != nullptr;
    static const bool test = getenv("HP2_STEERTEST") != nullptr;
    static bool tested;
    if (test && !tested) {
        tested = true;
        steer_selftest(c, orig);
    }
    if (off || pc_world_rate() == 30 || (rc && LW(rc) == 9)) {
        orig(c);
        return;
    }
    if (test) {
        static int said;
        if (said < 16) said++, fprintf(stderr, "steertest: a real step, the world's count %u, the step %.5f s, driver %08x\n", LW(gp - 19552), c.f[12].f, c.r[4].w[0]);
    }
    // Which steps get the car's scale fed back as the game does it: one in each thirtieth of a second of the world's clock, the step
    // on which the thirtieth begins (think_ticks: the count a replay keeps); every other step has it taken out. At 60 steady steps
    // that is every second step, as it was by the count's last bit; at any other rate, and when a step is long, it is still 30
    // times a second. HP2_STEERPARITY=1: by the count's last bit, as before 2026-11-14.
    static const bool parity = getenv("HP2_STEERPARITY") != nullptr;
    s64 tick, prev;
    think_ticks(gp, tick, prev);
    steer_step_60(c, orig, parity ? (LW(gp - 19552) & 1) != 0 : tick == prev, !scale_off);
}

// The driver's animation at 60 frames. AnimatedDriver::BuildQuaternionTable (0x1aa2f0, from the car's drawing) takes the pose in whole
// frames of the animations: the hands by the frame that CalculateSteeringFrameNumber makes of the steering (15 to 45, cut to a whole
// number), and each playing clip (a gear change, a hit, a look back) by AnimationPlayer::GetFrameNumber, one frame for two sixtieths of
// the world's clock. The animation's own functions take a frame as a float and cut it too. So at 60 frames a second a clip stood still
// every other frame and the hands moved in steps. Here, at 60 only, the part of a frame that those two cut off is kept, and the three
// functions that read the animation give the pose between the frame and the next by it: each bone's rotation turned the short way and
// made of length one again, the root's place in a straight line. Nothing but the picture reads the pose. At 30 nothing is touched;
// HP2_NODRIVER60=1: as the game does it.
static bool g_drv_on;           // inside BuildQuaternionTable, at 60 frames
static float g_drv_part;        // how far past its whole frame the pose that is taken next is: 0 to 1
static bool g_drv_told;

void HOOK_BuildQuaternionTable__14AnimatedDriverP10eAnimationP11bQuaternionP8bVector3(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NODRIVER60") != nullptr;
    g_drv_on = !off && pc_world_rate() > 30;
    g_drv_part = 0;
    orig(c);
    g_drv_on = false;
    g_drv_part = 0;
}

void HOOK_CalculateSteeringFrameNumber__14AnimatedDriver(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0];
    orig(c);
    if (!g_drv_on) return;
    const u32 w = LW(LW(self + 28));        // the steering's frame as it is kept, before it is cut
    float kept;
    memcpy(&kept, &w, 4);
    const float part = kept - (float)(s32)c.r[2].w[0];
    g_drv_part = part > 0.0f && part < 1.0f ? part : 0.0f;
}

void HOOK_GetFrameNumber__15AnimationPlayer(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    orig(c);
    if (!g_drv_on) return;
    const s32 past = (s32)(LW(gp - 19568) - LW(self + 4)), last = (s32)LW(self + 12), frame = (s32)c.r[2].w[0];
    g_drv_part = past > 0 && (past & 1) && (last == -1 || frame < last) ? 0.5f : 0.0f;
    if (g_drv_part > 0 && !g_drv_told) {
        g_drv_told = true;
        fprintf(stderr, "driver: a clip between its frames %d and %d (60 frames)\n", frame, frame + 1);
    }
}

// q = a turned toward b by t, the short way, of length one
static void drv_blend(float *q, const float *a, const float *b, float t)
{
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], s = dot < 0.0f ? -1.0f : 1.0f;
    float n = 0.0f;
    for (int k = 0; k < 4; k++) q[k] = a[k] + (b[k] * s - a[k]) * t, n += q[k] * q[k];
    if (n > 1e-12f) {
        n = 1.0f / sqrtf(n);
        for (int k = 0; k < 4; k++) q[k] *= n;
    } else memcpy(q, a, 16);
}

// The scenes before a race (NisManager) at 60 frames, the same way. NisManager::Render (0x1b2c90) has SetupForRendering (0x1b13f0) give
// the scene's characters their frame, GetFrameNumber (0x1b2c70): one for two ticks of the clock at gp-19564 since the scene began,
// kept as a float in each eAnimation (+48) and cut to a whole number by the functions below. On an odd tick the frame kept is made
// half a frame more here (unless it is the animation's last), and while the scene is drawn those functions give the pose between.
static bool g_nis_on;           // inside NisManager::Render, at 60 frames
static bool g_nis_told;

void HOOK_Render__10NisManagerP5eView(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NODRIVER60") != nullptr;
    g_nis_on = !off && pc_world_rate() > 30;
    orig(c);
    g_nis_on = false;
}

void HOOK_SetupForRendering__10NisManager(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    orig(c);
    if (!g_nis_on) return;
    const s32 past = (s32)(LW(gp - 19564) - LW(self + 72));
    if (past <= 0 || !(past & 1)) return;
    for (u32 at : {self + 128, self + 176}) {
        const u32 anim = LW(at), solid = anim ? LW(anim + 40) : 0;
        if (!solid) continue;
        const u32 w = LW(anim + 48);
        float frame;
        memcpy(&frame, &w, 4);
        if (frame < 0.0f || (int)frame + 1 >= (int)LH(solid + 68)) continue;
        frame = (float)(int)frame + 0.5f;
        u32 nw;
        memcpy(&nw, &frame, 4);
        SW(anim + 48, nw);
        if (!g_nis_told) {
            g_nis_told = true;
            fprintf(stderr, "driver: a scene's character between its frames %d and %d (60 frames)\n", (int)frame, (int)frame + 1);
        }
    }
}

// The frame after the one asked for is in the animation: there is something to go toward, and how far. For the driver the part is
// the one kept (g_drv_part); in a scene it is what the frame itself has past its whole number.
static bool drv_between(u32 solid, float frame, int &whole, float &part)
{
    whole = (int)frame;
    part = g_drv_on ? g_drv_part : g_nis_on ? frame - (float)whole : 0.0f;
    return part > 0.0f && part < 1.0f && whole >= 0 && whole + 1 < (int)LH(solid + 68);
}

void HOOK_GetRotation__15eAnimationSolidP11bQuaternionif(Ctx &c, void (*orig)(Ctx &))
{
    const u32 solid = c.r[4].w[0], out = c.r[5].w[0], bone = c.r[6].w[0];
    int whole;
    float part;
    if (!drv_between(solid, c.f[12].f, whole, part)) return orig(c);
    float a[4], b[4], q[4];
    orig(c);
    memcpy(a, host(out), 16);
    c.r[4].d[0] = solid, c.r[5].d[0] = out, c.r[6].d[0] = bone, c.f[12].f = (float)(whole + 1);
    orig(c);
    memcpy(b, host(out), 16);
    drv_blend(q, a, b, part);
    memcpy(host(out), q, 16);
}

void HOOK_GetRotations__15eAnimationSolidP11bQuaternionf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 solid = c.r[4].w[0], out = c.r[5].w[0], bones = LH(solid + 70);
    int whole;
    float part;
    static float a[256][4];
    if (!drv_between(solid, c.f[12].f, whole, part) || bones > 256) return orig(c);
    orig(c);
    memcpy(a, host(out), bones * 16);
    c.r[4].d[0] = solid, c.r[5].d[0] = out, c.f[12].f = (float)(whole + 1);
    orig(c);
    float *b = (float *)host(out);
    for (u32 i = 0; i < bones; i++) {
        float q[4], next[4];
        memcpy(next, b + i * 4, 16);
        drv_blend(q, a[i], next, part);
        memcpy(b + i * 4, q, 16);
    }
}

void HOOK_GetTranslation__15eAnimationSolidP8bVector3f(Ctx &c, void (*orig)(Ctx &))
{
    const u32 solid = c.r[4].w[0], out = c.r[5].w[0];
    int whole;
    float part;
    if (!drv_between(solid, c.f[12].f, whole, part)) return orig(c);
    float a[3], b[3];
    orig(c);
    memcpy(a, host(out), 12);
    c.r[4].d[0] = solid, c.r[5].d[0] = out, c.f[12].f = (float)(whole + 1);
    orig(c);
    memcpy(b, host(out), 12);
    for (int k = 0; k < 3; k++) a[k] += (b[k] - a[k]) * part;
    memcpy(host(out), a, 12);
}

// tCopManager::IsCopNearby (0x225d30) of a car, at the distance tPursuit's check of the player asks it with for a slow car: the manager
// at gp-15620, the distance the float at gp-15592. It only reads.
static bool cop_near(Ctx &c, u32 cops, u32 car)
{
    Ctx saved = c;
    c.r[4].d[0] = (u64)(s64)(s32)cops;
    c.r[5].d[0] = (u64)(s64)(s32)car;
    c.f[12].u = LW(c.r[28].w[0] - 15592);
    c.r[29].d[0] -= 0x200;
    ps2_call(c, 0x225d30);
    const bool near = c.r[2].w[0] != 0;
    c = saved;
    return near;
}

// A reset during a chase (after spartaque12's pull request 10 to the release repository). RealDriver::JoyHandler_ResetCar puts the car
// back on the road (Car::ResetToRoutePoint, 0x132f20), which marks it as just reset, car+2140 = 2, counted down by Car::Drive.
// tPursuit::IsChasedCarStoppable (0x22bea0) takes a blinking car with that mark for busted, with no cop near or speed asked, so on the
// PS2 a reset is an arrest for as long as the chase lasts, the cops long out of sight. Here it is an arrest only with a cop within the
// bust's distance when the reset is asked; else the mark is put back as it was: the car still goes back and blinks, the chase goes on.
// The mark is read by nothing else but the replay's snapshot. The cops are asked only when the handler is going to reset: a press (a2's
// low byte), nothing at driver+572, a car with a player (car+24), a cop manager; whether the player may reset (Player::IsAllowedToReset)
// is left to the handler, as without a reset the mark stays as it was anyway. HP2_PS2RESET: the PS2's way. Never in the attract demo
// (RCSTATE_REPLAY_DEMO_MODE, a PS2 recording).
void HOOK_JoyHandler_ResetCar__10RealDriver12JoystickPort8JoyEventUcPv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], rc = LW(gp - 22216), drv = c.r[7].w[0], cops = LW(gp - 15620);
    static const bool ps2 = getenv("HP2_PS2RESET") != nullptr;
    const u32 car = drv ? LW(drv + 560) : 0;
    if (ps2 || (rc && LW(rc) == 9) || !cops || !car || LW(drv + 572) || !(c.r[6].w[0] & 255) || !LW(car + 24) || cop_near(c, cops, car)) {
        orig(c);
        return;
    }
    const u32 was = LW(car + 2140);
    orig(c);
    SW(car + 2140, was);
}

void HOOK_Think__15AICarControllerf(Ctx &c, void (*orig)(Ctx &))
{
    struct Logged {                         // TEMP HP2_AILOG=1: the racers' (and whoever else thinks here) places across their lines
        Ctx &c;
        u32 driver;
        ~Logged()
        {
            static const bool on = getenv("HP2_AILOG") != nullptr;
            if (on) ai_line_log(c, driver, "ai");
        }
    } logged{c, c.r[4].w[0]};
    const u32 gp = c.r[28].w[0], rc = LW(gp - 22216);
    // the attract demo (RCSTATE_REPLAY_DEMO_MODE) is a PS2 recording, its racers' thinking that of 30 frames; a replay made here thinks as it
    // was made
    if (pc_world_rate() == 30 || (rc && LW(rc) == 9)) {
        orig(c);
        return;
    }
    const u32 world = LW(gp - 22120), car = LW(c.r[4].w[0]);
    const int first = (int)LW(world + 32), count = (int)LW(world + 36) - first;
    int me = -1;
    for (int i = 0; i < count && i < 8; i++)
        if (LW(world + 44 + (u32)(first + i) * 4) == car) me = i;
    if (me < 0) {                   // traffic and cops: their own timing
        orig(c);
        return;
    }
    const s32 real = (s32)LW(gp - 19552);
    u32 uw = LW(gp - 19572);
    float wt;
    memcpy(&wt, &uw, 4);
    // Whose turn: the thirtieths of a second the world's clock has passed since the frame before. That frame's count is kept
    // (g_think_tick), and a replay must go on from the count the race had there: a replay starts from a snapshot, and with the count
    // left from wherever the race had got to, its first step gave a racer a turn the recording had not given, or took one away. A
    // racer that thinks at another step drives a little differently, the world leaves the recording, and the game closes the replay.
    // So the count is kept with each snapshot of the race and put back when a replay starts from it (native_think_state,
    // native_think_restore; the snapshot hooks of pcplatform.cpp).
    s64 tick, prev;
    think_ticks(gp, tick, prev);
    bool turn = false;
    if (tick < prev) turn = tick % 8 == me;             // the clock went back: another race
    else if (tick - prev >= 8) turn = true;
    else
        for (s64 t = prev + 1; t <= tick; t++)
            if (t % 8 == me) turn = true;
    const int want = turn ? me : (me + 1) % 8;          // past the last racer, or another's place: no one's or not mine
    s32 fake = real - (((real % 8) - want + 8) % 8);
    if (fake < 0) fake += 8;
    SW(gp - 19552, (u32)fake);
    orig(c);
    SW(gp - 19552, (u32)real);
}

// The draw distance. An object of the scenery shows while it is 2 pixels of the GS's or more, and its levels of detail go by the same size, H * r / distance
// (scenerycull.md, DrawAScenery). So the size is taken with a larger H for the players' views, and far things stay, on their better levels. The maps of the
// environment (views 4 to 9) keep what they had. SceneryCullInfo: pView +128, H +192; eView: ID +0.
static bool player_view(u32 info)
{
    const u32 view = LW(info + 128), id = view ? LW(view) : 0;
    return id >= 1 && id <= 3;
}

void HOOK_TreeCull__20ScenerySectionHeaderP15SceneryCullInfo(Ctx &c, void (*orig)(Ctx &))
{
    const u32 info = c.r[5].w[0];
    if (g_cfg.draw_distance == 100 || !player_view(info)) {
        orig(c);
        return;
    }
    const u32 h = LW(info + 192);
    float f;
    memcpy(&f, &h, 4);
    f *= g_cfg.draw_distance * 0.01f;
    u32 scaled;
    memcpy(&scaled, &f, 4);
    SW(info + 192, scaled);
    orig(c);
    SW(info + 192, h);
}

// The level of detail (Graphics, Level of Detail: Maximum, the default). DrawAScenery takes the first LOD k with size >= FarClipSize[k] that has a model
// (scenerycull.md): FarClipSize[0] at 0 for the call gives every object that is drawn its LOD 0. ScenerySectionHeader: pSceneryInfo +20,
// pSceneryInstance +28; SceneryInstance 48 bytes, the kind at +12; SceneryInfo 40 bytes, FarClipSize[3] int16 at +12, pModel[3] at +20.
// HP2_LODFLIP: Maximum and Original by turns, 60 frames each, and the vertices and draws of each in the log: the setting measured on the
// same scenes

// TEMP (HP2_LODLOG=1): what is still drawn below its best model. Scenery: the kinds with no first model, which go by their size as on the
// PS2 (each kind once, and the counts every 600 frames). Cars: every 20th frame each car of the player's view, with its size on the screen
// (the game's own GetPixelSize for a sphere of 3), the strips its Render handed over and the two Force tweakables as Render found them.
static bool max_detail_now() { return g_lod_flip_now >= 0 ? g_lod_flip_now != 0 : g_cfg.max_detail != 0; }

// The working build's Reflections: Optimized (2026-12-02, the user's word): the mirror's view (target 7) and the six faces round the
// car (targets 8 to 13) choose their models as the PS2 does, by the size; the players' views keep Level of Detail at Maximum. Known
// by the view's target (eView +48, its ID at +0), not the view's ID. Scenery: cull_view_native and HOOK_DrawAScenery; cars:
// HOOK_Render__13CarRenderInfo (ForceCarLOD, ForceTireLOD and 0x32fc30 as the game's for the call, the sphere-map flag left).
static bool view_max_detail(u32 view)
{
    if (!max_detail_now()) return false;
    if (g_cfg.reflections != 3 || !view) return true;
    const u32 target = LW(view + 48), id = target ? LW(target) : 0;
    return !(id == 7 || (id >= 8 && id <= 13));
}
static bool g_car_reduced;                  // a car is being rendered into the mirror or a face, at the game's levels (above)
static bool g_car_force_ours;               // ForceCarLOD and ForceTireLOD are 0 by car_detail, not by a car screen
static const bool g_lod_log = getenv("HP2_LODLOG") != nullptr;
static u64 g_lod_scenery, g_lod_scenery_bare;

// A car under 18 pixels of the GS's is drawn without its reflections: CarRenderInfo::Render (0x121258) hands eModel::Render the flag 1,
// which RenderStrips (0x10ddac) turns into the mask 0x100, the sphere map's pass. Those are the PS2's pixels: at 1080 lines such a car is 43
// high, and it goes dull in plain sight. With Level of Detail at Maximum the flag is taken off again, unless the caller of Render asked
// for it itself (its own flags, the tenth argument).
void F_00107600(Ctx &c);
static bool g_car_size_next;                // the next GetPixelSize is CarRenderInfo::Render's own, of the car

// A car is not drawn under 4 pixels of the GS's (0x120f90). The draw distance takes the size as larger for the players' views, as it does
// for the scenery, so a car shows as far as the things around it. Its levels of detail are forced or go the better way with it.
void HOOK_GetPixelSize__5eViewPC8bVector3f(Ctx &c, void (*orig)(Ctx &))
{
    const bool car = g_car_size_next;
    g_car_size_next = false;
    const u32 view = c.r[4].w[0];
    orig(c);
    if (!car || g_cfg.draw_distance == 100 || !view) return;
    const u32 id = LW(view);
    if (id < 1 || id > 3) return;
    c.r[2].d[0] = (u64)(s64)((s64)(s32)c.r[2].w[0] * g_cfg.draw_distance / 100);
}
static u64 g_lod_kept_reflections;

static bool g_in_scenery;                   // StuffScenery's hook is on the stack
void HOOK_Render__6eModelP8bMatrix4P13eLightContextUi(Ctx &c, void (*orig)(Ctx &))
{
    {   // (the PS2 stream's share: NativeObjStats::game_models)
        const int who = g_in_car_render ? 1 : g_in_scenery ? 0 : 2;
        const u32 model = c.r[4].w[0], solid = model ? LW(model + 12) : 0;
        g_frame.obj_stats.game_models[who]++;
        if (solid) g_frame.obj_stats.game_strips[who] += (u32)std::max<s32>(0, (s16)LH(solid + 52));
        if (who == 2 && solid) {            // (2026-12-15, stage A) which they are: a line once a model, its name and whose call
            static std::unordered_set<u32> told;
            if (told.size() < 120 && told.insert(solid).second) {
                char name[25] = {};
                for (int k = 0; k < 24; k++) {
                    const char ch = (char)LB(solid + 16 + (u32)k);
                    if (!ch) break;
                    name[k] = ch >= 32 && ch < 127 ? ch : '?';
                }
                fprintf(g_hle_log, "native: stage A, a model of the PS2 stream's rest (a line once each): %s (%d strips), asked from 0x%x\n",
                        name[0] ? name : "(no name)", (int)(s16)LH(solid + 52), c.r[31].w[0]);
            }
        }
    }
    if (g_in_car_render && !g_car_asked_plain && (c.r[7].w[0] & 1) && max_detail_now() && !g_car_reduced) {
        c.r[7].d[0] = c.r[7].w[0] & ~1u;
        g_lod_kept_reflections++;
    }
    const u32 was_model = g_model_now;
    g_model_now = c.r[4].w[0];
    orig(c);
    g_model_now = was_model;
}

void HOOK_Render__13CarRenderInfoP5eViewPC8bVector3PC8bMatrix4P8bMatrix4T4Uii(Ctx &c, void (*orig)(Ctx &))
{
    const bool was_in = g_in_car_render, was_plain = g_car_asked_plain;
    const u32 was_car = g_car_now;
    g_in_car_render = true;
    g_car_asked_plain = (c.r[10].w[0] & 1) != 0;
    g_car_now = c.r[4].w[0] ? LW(c.r[4].w[0]) : 0;
    struct Leave {
        bool in, plain;
        u32 car;
        ~Leave() { g_in_car_render = in, g_car_asked_plain = plain, g_car_now = car; }
    } leave{was_in, was_plain, was_car};
    // the working build's Optimized reflections: the mirror and the faces at the game's levels of detail (view_max_detail)
    struct Lod {
        bool was, on;
        u32 w30, car, tire;
        ~Lod()
        {
            if (on) SW(0x32fc30, w30), SW(0x32fc60, car), SW(0x32fc64, tire);
            g_car_reduced = was;
        }
    } lod{g_car_reduced, false, 0, 0, 0};
    if (max_detail_now() && !view_max_detail(c.r[5].w[0])) {
        g_car_reduced = true;
        lod.on = true, lod.w30 = LW(0x32fc30), lod.car = LW(0x32fc60), lod.tire = LW(0x32fc64);
        SW(0x32fc30, 0);
        if (g_car_force_ours && lod.car == 0 && lod.tire == 0) SW(0x32fc60, (u32)-1), SW(0x32fc64, (u32)-1);
    }
    // 120 pictures a second: what this call adds to the lists is this car's (mid_car_end)
    struct Owned {
        Ctx &c;
        u32 info, from;
        float pose[16];
        ~Owned() { mid_car_end(c, info, from, pose); }
    } owned{c, c.r[4].w[0], 0, {}};
    owned.from = mid_car_begin(c, owned.pose);
    // (stage 8) the call's owner and the car's move, for its parts the card draws (obj_car_emit)
    struct Call {
        CarCall was;
        ~Call() { g_car_call = was; }
    } call{g_car_call};
    g_car_call = car_call_of(c.r[4].w[0], owned.from, owned.pose);
    if (!g_lod_log) {
        g_car_size_next = true;
        orig(c);
        g_car_size_next = false;
        return;
    }
    const u32 info = c.r[4].w[0], view = c.r[5].w[0], pos = c.r[6].w[0];
    const u32 id = view ? LW(view) : 0, type = LW(info + 8), car = LW(info);
    const s32 force_car = (s32)LW(0x32fc60), force_tire = (s32)LW(0x32fc64);
    int size = -1;
    if (id == 1 && g_frame_no % 20 == 0) {
        Ctx t = c;
        t.r[4].d[0] = view;
        t.r[5].d[0] = pos;
        t.f[12].f = 3.0f;
        g_car_size_next = false;
        F_00107600(t);                      // through the hook above, as any other caller's: the game's own size
        size = (int)t.r[2].w[0];
    }
    const u32 before = g_added_strips;
    g_car_size_next = true;
    orig(c);
    g_car_size_next = false;
    if (size >= 0 || (id == 1 && (force_car != 0 || force_tire != 0))) {
        float p[3];
        memcpy(p, host(pos), 12);
        fprintf(g_hle_log, "lodlog: car frame %u info %08x type %08x car %08x size %d strips %u force %d %d kept %llu at %.0f %.0f %.0f\n", g_frame_no, info, type, car, size,
                g_added_strips - before, force_car, force_tire, (unsigned long long)g_lod_kept_reflections, p[0], p[1], p[2]);
    }
}

// ---- ScenerySectionHeader::DrawAScenery (0x14fe18) ---------------------------------------------------
// Called for every object of the scenery in sight: is it large enough on the screen, which of its models, and its matrix into the
// frame's memory. As generated code it was a few per cent of the game's thread, and twice that again in the EE's exact square root and
// division it makes for the size in pixels, both of the slow kind (a table of 2 MB, the divider's 25 steps).
// Here: the same statements for the vectors (the same VU0 and FPU helpers), the port's own code for the rest, and the size in pixels
// by das_pixels below. HP2_NODASNATIVE=1: the game's code. HP2_DASCHECK=<n>: every n-th call runs both on the same memory and
// compares it all (with HP2_NOMEMWATCH=1), and every size in pixels is made both ways and compared.
void F_0010ccb0(Ctx &c);                    // ClassifyAABB(min, max, matrix)
void F_0014fda8(Ctx &c);                    // CreateFacadeMatrix(out, position, camera)

static inline s32 das_cvt(float v) { return (s32)(v >= 2147483647.0f ? 0x7FFFFFFFu : v <= -2147483648.0f ? 0x80000000u : (u32)(s32)v); }
static inline bool das_normal(float f) { return (ee_bits(f) >> 23 & 255) - 1 < 254; }
static u64 g_das_quick, g_das_exact, g_das_wrong;
static thread_local bool t_das_count = true;    // a worker does not count: the counters are the game's thread's

// The size as the game has it: (int)(h * reach / (sqrt(len2) - reach)), or (int)h when the object is nearer than twice its reach, with
// the EE's root, subtraction, multiplication and division.
static s32 das_pixels_exact(float len2, float reach, float h)
{
    const float away = ee_sub(ee_sqrt(len2), reach);
    return das_cvt(EE_LT(reach, away) ? ee_div(ee_mul(reach, h), away) : h);
}

// The same number without the EE's root and divider. Each of the two gives the host's result cut toward zero or one unit in the last
// place more (eefloat.h), so there are at most four values the EE's size can be, all cheap; the size is a whole number, and unless one
// of them falls on the other side of a whole number (once in tens of thousands) they all say the same. Then that is the answer, and
// else the exact way is taken.
static s32 das_pixels(float len2, float reach, float h)
{
    static const bool verify = getenv("HP2_DASCHECK") != nullptr;
    s32 quick = 0;
    bool sure = das_normal(len2) && das_normal(reach) && das_normal(h);
    if (sure) {
        const float root = std::sqrt(std::fabs(len2));     // this thread rounds toward zero
        bool first = true;
        auto take = [&](s32 v) {
            if (first) quick = v, first = false;
            else if (v != quick) sure = false;
        };
        for (u32 up = 0; up < 2 && sure; up++) {
            const float away = ee_sub(ee_float(ee_bits(root) + up), reach);
            if (!EE_LT(reach, away)) {
                take(das_cvt(h));
                continue;
            }
            const float top = ee_mul(reach, h);
            if (!das_normal(away) || !das_normal(top)) {
                sure = false;
                break;
            }
            const float q = top / away;
            if (!das_normal(q) || !das_normal(ee_float(ee_bits(q) + 1))) {
                sure = false;
                break;
            }
            take(das_cvt(q));
            take(das_cvt(ee_float(ee_bits(q) + 1)));
        }
    }
    if (sure && !verify) {
        if (t_das_count) g_das_quick++;
        return quick;
    }
    const s32 exact = das_pixels_exact(len2, reach, h);
    if (!t_das_count) return exact;
    if (sure) {
        g_das_quick++;
        if (exact != quick && g_das_wrong++ < 20)
            fprintf(g_hle_log, "dascheck: size %d, the exact way %d (len2 %08x reach %08x h %08x)\n", quick, exact, ee_bits(len2), ee_bits(reach), ee_bits(h));
    } else {
        g_das_exact++;
    }
    return exact;
}

static void draw_a_scenery_native(Ctx &c)
{
    const u32 header = c.r[4].w[0], index = c.r[5].w[0], cull = c.r[6].w[0];
    const u32 gp = c.r[28].w[0], sp = c.r[29].w[0] - 128;
    const u64 ra = c.r[31].d[0];
    u32 state = c.r[7].w[0];
    const bool classify = c.r[7].d[0] == 1;
    const u32 inst = LW(header + 28) + index * 48;
    rs_arg(c, 29, sp);
    auto leave = [&] {
        rs_arg(c, 29, sp + 128);
        c.r[31].d[0] = ra;
    };
    if (classify) {
        // the object's box against the view: 1 partly in sight, 2 wholly, 0 not
        for (u32 i = 0; i < 3; i++) {
            const float lo = (float)(s32)(s16)LH(inst + i * 2), hi = (float)(s32)(s16)LH(inst + 6 + i * 2);
            SW(sp + i * 4, ee_bits(lo));
            SW(sp + 16 + i * 4, ee_bits(hi));
        }
        rs_arg(c, 4, sp);
        rs_arg(c, 5, sp + 16);
        rs_arg(c, 6, cull + 64);
        c.r[31].d[0] = 0x14fee0;
        F_0010ccb0(c);
        state = c.r[2].w[0];
        if (!c.r[2].d[0]) return leave();
    }
    const u32 kind = LW(header + 20) + (u32)((s32)(s16)LH(inst + 12) * 40);
    const u32 flags = (u32)(s32)(s16)LH(inst + 14);
    if (flags & LW(cull + 132) & 255) return leave();
    // the way from the camera to the object, along the view and in length: the game's statements
    op_lqc2(c, 1, cull + 160);
    op_lqc2(c, 3, inst + 16);
    c.f[1].u = LW(kind + 36);
    VU_vsub(c, 0x4be118ecu);
    c.f[0].u = 0x40800000u;
    op_lqc2(c, 2, cull + 176);
    SQ(sp, c.vf[3].q);
    FPU_add_s(c, 2, 1, 0);
    op_lqc2(c, 3, sp);
    VU_vmul(c, 0x4bc218aau);
    VU_vaddy(c, 0x4b021041u);
    VU_vaddz(c, 0x4b020842u);
    FPU_neg_s(c, 1, 2, 0);
    c.f[0].u = ee_bits(c.vf[1].f[0]);
    FPU_c_lt_s(c, 0, 0, 1);
    s32 pixels = 0;
    if (!(c.fcr31 & FCR31_C)) {
        VU_vmul(c, 0x4bc3186au);
        VU_vaddy(c, 0x4b010881u);
        VU_vaddz(c, 0x4b011082u);
        pixels = das_pixels(c.vf[2].f[0], ee_float(c.f[2].u), ee_float(LW(cull + 192)));
    }
    if (pixels < 2) return leave();
    // the first of the three models the object is large enough for, and has
    u32 model = 0;
    s32 lod = -1;
    if (!(pixels < (s32)(s16)LH(kind + 12)) && LW(kind + 20)) {
        model = LW(kind + 20);
        lod = 0;
    } else {
        for (s32 i = 1; i < 3; i++) {
            if (pixels < (s32)(s16)LH(kind + 12 + (u32)i * 2)) continue;
            const u32 m = LW(kind + 20 + (u32)i * 4);
            if (!m) continue;
            model = m;
            lod = i;
            break;
        }
    }
    if (!model) return leave();
    auto less = [](u32 a, u32 b) { return (u64)(s64)(s32)a < (u64)(s64)(s32)b; };
    if (LH(inst + 14) & 512) {              // drawn where it stands, without a matrix of its own
        const u32 slot = LW(cull + 140);
        if (less(slot, LW(cull + 144))) {
            SW(cull + 140, slot + 8);
            SW(slot, model + state);
            SW(slot + 4, 0);
        }
        return leave();
    }
    const u32 pos = LW(gp - 19388), top = pos + 64;
    if (!less(top, LW(gp - 19384))) {       // FRAME_MALLOC's failure
        const u32 failed = LW(gp - 19368);
        SW(gp - 19372, 1);
        SW(gp - 19368, failed + 64);
        return leave();
    }
    SW(gp - 19388, top);
    const u32 matrix = pos;
    if ((s8)LB(kind + (u32)lod + 32)) {
        op_lqc2(c, 1, inst + 16);
        SQ(sp, c.vf[1].q);
        rs_arg(c, 4, matrix);
        rs_arg(c, 5, sp);
        rs_arg(c, 6, cull + 160);
        c.r[31].d[0] = 0x1500d0;
        F_0014fda8(c);
    } else {
        const float unit = ee_float(0x38800000u);       // 2^-14
        for (u32 row = 0; row < 3; row++) {
            SW(matrix + row * 16 + 12, 0);
            for (u32 col = 0; col < 3; col++)
                SW(matrix + row * 16 + col * 4, ee_bits(ee_mul((float)(s32)(s16)LH(inst + 28 + row * 6 + col * 2), unit)));
        }
    }
    op_lqc2(c, 1, inst + 16);
    SQ(matrix + 48, c.vf[1].q);
    SW(matrix + 60, 0x3f800000u);
    if ((u32)(s32)(s16)LH(inst + 14) & LW(cull + 132) & 256) SW(matrix + 56, ee_bits(ee_add(ee_float(LW(matrix + 56)), 2.0f)));
    const u32 slot = LW(cull + 140);
    if (less(slot, LW(cull + 144))) {
        SW(cull + 140, slot + 8);
        SW(slot + 4, matrix);
        SW(slot, model + state);
    }
    leave();
}

// Both ways on the same memory, as render_strips_check: the game's code first, everything put back, the port's, and the game's 32 MB,
// the PC's memory past them and the scratchpad compared whole but for the dead stack under the frame.
static void native_ab_check(Ctx &c, void (*orig)(Ctx &), void (*mine)(Ctx &), const char *name)
{
    static std::vector<u8> before, after;
    static u8 spr_before[0x4000], spr_after[0x4000];
    static u64 checks, bad;
    const size_t total = 0x02000000 + (size_t)g_ext_size;
    before.resize(total);
    after.resize(total);
    const Ctx c0 = c;
    const u32 sp = c.r[29].w[0];
    const bool eie = g_eie;
    g_eie = false;
    memcpy(before.data(), g_ram, total);
    memcpy(spr_before, g_spr, sizeof spr_before);
    orig(c);
    const Ctx c1 = c;
    memcpy(after.data(), g_ram, total);
    memcpy(spr_after, g_spr, sizeof spr_after);
    memcpy(g_ram, before.data(), total);
    memcpy(g_spr, spr_before, sizeof spr_before);
    c = c0;
    mine(c);
    checks++;
    const u8 *stack = host(sp);
    auto dead = [&](const u8 *p) { return stack && p < stack && p >= stack - 0x1800; };
    u32 differ = 0;
    auto compare = [&](const u8 *got, const u8 *game, size_t n, u32 guest, const char *what) {
        if (!memcmp(got, game, n)) return;
        for (size_t i = 0; i < n; i += 4) {
            if (!memcmp(got + i, game + i, 4) || dead(got + i)) continue;
            if (differ++ < 8) {
                u32 a, b;
                memcpy(&a, got + i, 4), memcpy(&b, game + i, 4);
                fprintf(g_hle_log, "abcheck: %s: %s %08x: the port's %08x, the game's %08x\n", name, what, guest + (u32)i, a, b);
            }
        }
    };
    compare(g_ram, after.data(), total, 0, "memory");
    compare(g_spr, spr_after, sizeof spr_after, 0x70000000, "scratchpad");
    for (int r : {16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30, 31})
        if (c.r[r].d[0] != c1.r[r].d[0]) {
            differ++;
            fprintf(g_hle_log, "abcheck: %s: register %d: the port's %08x, the game's %08x\n", name, r, c.r[r].w[0], c1.r[r].w[0]);
        }
    if (differ) bad++;
    if (differ || checks % 200 == 0)
        fprintf(g_hle_log, "abcheck: %s: %llu calls compared, %llu not the same; sizes in pixels: %llu the quick way, %llu the exact, %llu wrong\n", name,
                (unsigned long long)checks, (unsigned long long)bad, (unsigned long long)g_das_quick, (unsigned long long)g_das_exact,
                (unsigned long long)g_das_wrong),
            fflush(g_hle_log);
    memcpy(g_ram, after.data(), total);
    memcpy(g_spr, spr_after, sizeof spr_after);
    c = c1;
    g_eie = eie;
}

static void draw_a_scenery(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NODASNATIVE") != nullptr;
    static const int check = getenv("HP2_DASCHECK") ? atoi(getenv("HP2_DASCHECK")) : 0;
    if (off) {
        orig(c);
        return;
    }
    if (check > 0) {
        static u64 calls;
        if (!calls) {
            // the quick size against the exact one on numbers of every kind, the near ones (the object almost at its reach) most of all:
            // das_pixels compares the two itself and counts
            u32 seed = 12345;
            auto rnd = [&] { return seed = seed * 1664525u + 1013904223u; };
            auto in = [&](float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) * (1.0f / 16777216.0f); };
            const u64 quick0 = g_das_quick, exact0 = g_das_exact, wrong0 = g_das_wrong;
            for (int i = 0; i < 6000000; i++) {
                const float reach = in(0.3f, 400.0f), h = in(50.0f, 6000.0f);
                const int kind = i % 4;
                const float away = kind == 0 ? in(0.0f, 4000.0f) : kind == 1 ? reach * in(0.99f, 1.01f) : kind == 2 ? reach * in(1.0f, 3.0f) : in(0.0f, 30.0f);
                const float dist = reach + away;
                das_pixels(dist * dist, reach, h);
            }
            fprintf(g_hle_log, "dascheck: 6000000 made-up sizes: %llu the quick way, %llu the exact, %llu wrong\n", (unsigned long long)(g_das_quick - quick0),
                    (unsigned long long)(g_das_exact - exact0), (unsigned long long)(g_das_wrong - wrong0));
            fflush(g_hle_log);
        }
        if (++calls % (u64)check == 0) {
            native_ab_check(c, orig, draw_a_scenery_native, "DrawAScenery");
            return;
        }
    }
    draw_a_scenery_native(c);
}

static inline bool far_copy(u32 cull, u32 header, u32 index);        // the far scenery (below)
void HOOK_DrawAScenery__20ScenerySectionHeaderiP15SceneryCullInfoi(Ctx &c, void (*orig)(Ctx &))
{
    if (far_copy(c.r[6].w[0], c.r[4].w[0], c.r[5].w[0])) return;       // drawn by another section (the far scenery)
    if (!view_max_detail(c.r[6].w[0] ? LW(c.r[6].w[0] + 128) : 0)) {
        draw_a_scenery(c, orig);
        return;
    }
    const u32 header = c.r[4].w[0], index = c.r[5].w[0];
    const u32 instances = LW(header + 28), infos = LW(header + 20);
    const u32 info = instances && infos ? infos + 40 * (u32)LH(instances + 48 * index + 12) : 0;
    if (g_lod_log) {
        g_lod_scenery++;
        if (info && !LW(info + 20)) {
            g_lod_scenery_bare++;
            static std::vector<u32> told;
            if (std::find(told.begin(), told.end(), info) == told.end() && told.size() < 4000) {
                told.push_back(info);
                fprintf(g_hle_log, "lodlog: scenery kind %08x section %u has no first model: names %08x %08x %08x, far clips %d %d %d, models %08x %08x %08x\n", info,
                        LW(header + 8), LW(info), LW(info + 4), LW(info + 8), (s16)LH(info + 12), (s16)LH(info + 14), (s16)LH(info + 16), LW(info + 20),
                        LW(info + 24), LW(info + 28));
            }
        }
        if (g_lod_scenery % 200000 == 0)
            fprintf(g_hle_log, "lodlog: scenery frame %u: %llu drawn so far, %llu of them of a kind with no first model\n", g_frame_no,
                    (unsigned long long)g_lod_scenery, (unsigned long long)g_lod_scenery_bare);
    }
    if (!info || !LW(info + 20)) {
        draw_a_scenery(c, orig);
        return;
    }
    const u16 was = LH(info + 12);
    SH(info + 12, 0);
    draw_a_scenery(c, orig);
    SH(info + 12, was);
}

// The cars' reflections (Graphics, Reflections). The game draws the six views round the car by a table: a row of six words a phase at
// 0x2D6FD0, the frame's number modulo 4 picks the row with one view on the screen (the six rows from the table's start) and modulo 6 on
// a split screen (the six rows 144 bytes on); eEnvMap::UpdateCameras (0x1175c8) makes a view active where its word is above 0. The
// game's rows: ahead and below every frame with one of the other four in turn, and one view a frame on a split screen. Advanced
// and High: all six in every row. Our fold takes the views a frame drew, so nothing else is to change.
static void reflections_schedule()
{
    static const u32 table = 0x2d6fd0;
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    static u32 game[72];
    static int applied = -1;
    if (applied < 0)
        for (u32 i = 0; i < 72; i++) game[i] = LW(table + i * 4);
    const int want = (g_cfg.reflections == 1 || g_cfg.reflections == 2) && !exact ? 1 : 0;      // (3, the working build's Optimized: the game's)
    if (want == applied) return;
    for (u32 i = 0; i < 72; i++) SW(table + i * 4, want ? 1 : game[i]);
    applied = want;
}

// ForceCarLOD, ForceTireLOD (carrender.c): -1 the game's choice by the car's size, else that level. The car screens set and put them back
// themselves, around their own drawing.
static void car_detail()
{
    bool &ours = g_car_force_ours;
    const u32 car = 0x32fc60, tire = 0x32fc64;
    static const bool flip = getenv("HP2_LODFLIP") != nullptr;
    if (flip) g_lod_flip_now = (int)(g_frame_no / 60 % 2);
    // 0x32fc30 (gp-0x5cc0), read only by CarRenderInfo::Render (0x121acc): not zero, and a car that renders its driver does so at any size,
    // not only over 50, 75 or 100 pixels of the GS's. The driver's own level of detail still goes by the size.
    SW(0x32fc30, max_detail_now() ? 1 : 0);
    if (max_detail_now()) {
        if ((s32)LW(car) == -1 && (s32)LW(tire) == -1) {
            SW(car, 0);
            SW(tire, 0);
            ours = true;
        }
    } else if (ours) {
        SW(car, (u32)-1);
        SW(tire, (u32)-1);
        ours = false;
    }
}

// ---- the far scenery (2026-12-11, the user's "Да, делай") -------------------------------------------------------------------
// A track's scenery is in sections by number, ScenerySectionHeaderTable (0x2f8fe8, 300 of them): 0-89 the near ones, 90-99 those
// every view draws, 100-299 the far scenery. The far sections come only from the visible zone the camera is in (its list, below):
// a zone lists the far ones that can be seen from it. So a step of the camera into the next zone (the chase camera brought in a
// little, the car standing) took some far things away and brought others: on Coastal a tree far off in the middle of the picture
// went (the user, 2026-12-11; TRACKB11: zone 12 lists 212 224 225 228 266, zone 13 111 115 123 274 275). A far section is mostly
// copies: 111 is 11 object for object, 114 is 14; on TRACKB11 of the far sections' 1460 objects 1135 are a near section's and of
// the rest 265 are in more than one far section. A player's view with the draw distance above the PS2's takes every loaded near
// section already (below) and now the far sections any zone of the track lists, whichever the camera is in, with each object once:
// a far one that is a near section's or an earlier far section's is left out for that view (cull_section, HOOK_DrawAScenery),
// which also ends the double drawing of a zone's 1xx over the near section the port added. The same one is the same model with
// the same flags, within 1 m across and 15 m up or down, whatever its turn: the far copies are mostly the near object to the byte,
// but some stand a little higher or lower, the far sections' own ground under them (all 30 tracks: 41206 to the byte, 66 not,
// at most 0.4 m across and 12 m up or down, mostly the redwoods). Those were drawn twice, one in the other: Coastal's grey sheds
// on stilts (S60_MILLBUILDB1) in near section 64 and 2.2 m higher in far 268, their walls in one plane with the planks 2.2 m
// apart, flickering as the camera moved (the user, 2026-12-11: "the texture and shade on this garage flicker"). Further apart it
// is another object: a city tower's storeys, the same model 22 m above one another; the trees of a forest line 3 m apart.
// The far sections no zone of the track lists stay out (the other courses' of the place). HP2_FARZONES=0: the camera's zone, as before.
struct FarScenery {
    u64 sig = 0;
    bool listed[300] = {};                  // a far section some zone of the track lists
    std::vector<u8> copy[300];              // a far section's objects that are drawn by another section: 1
};
static FarScenery g_far;
static u32 g_far_frame = ~0u;
static u32 g_far_view;                      // the SceneryCullInfo whose view takes the far sections whole, each object once (0: none)
static const bool g_far_off = getenv("HP2_FARZONES") && atoi(getenv("HP2_FARZONES")) == 0;

// ---- far objects that are near ones under another model (2026-12-11, the user's "Делай правку") ------------------------------
// The test below takes a far object for a near one's copy when it is the same model at the same place. Two more kinds of copy
// are in the far sections, and both were drawn over what they copy since the far sections came whole:
// - the same shapes under another model: the rope bridge's B pillars, ropes and beams in the Island's far 229 are near 22's and
//   23's A ones vertex for vertex, and BRIDGEPILLARS_S222-EXPO (far 222 of the other Island courses) is both near pillars as one
//   model. Drawn twice to the same depths: no flicker, twice the work.
// - a coarse copy of the near ground: MARTINSPEAK (the Island's far 234, 32 triangles) is the mountain whose fine slopes are the
//   near sections 65, 66 and 67. The zones that list 234 (11, 12, 13) never list 65-67, so the PS2 draws one or the other; the
//   port drew both, the coarse slope in the fine one (half its area within 2 m of it, a third under it): the mountain's texture
//   flickered, and the volcano's soft smoke, faded by the depth behind it, with it (the user, 2026-12-11: "the smoke in the
//   middle flickers far off and the light grey haze goes; the mountain's texture flickers").
// So once a track's sections are known each far object left drawn is laid against the near objects whose boxes it meets (of the
// sections 0-89 the port adds, and hidden on no view the far one shows on): a copy when each of its vertices is one of theirs
// (2 cm), or when its top, cell by cell, keeps to theirs: at least 40 % of its area within 2 m of them and at least 20 % under
// them by more than half a metre, a surface lying in the ground and not a thing standing on it. On all 30 tracks (the files, by
// work/farlod): of the 833 far objects with no near model of their own, MARTINSPEAK alone; the closest of the rest, ferns and a
// forest line in the woods, 22 % within 2 m and none of it under. HP2_FARGROUND=0: these drawn as before.
static const bool g_far_ground_off = getenv("HP2_FARGROUND") && atoi(getenv("HP2_FARGROUND")) == 0;

struct FarShape {
    u32 solid = 0;
    std::vector<float> v;                   // the vertices, x y z, placed in the world
    std::vector<u32> tri;                   // three to a triangle
};

// An object's model drawn at Maximum (the first of its three it has), placed as cull_keep places it: by its turn and place, or
// as it stands (flags 512). False for none, or for a facade, which is turned to the camera.
static bool far_shape(u32 header, u32 inst, FarShape &s)
{
    s.solid = 0, s.v.clear(), s.tri.clear();
    const u32 kinds = LW(header + 20), nkinds = LW(header + 24);
    const u32 index = (u32)(s32)(s16)LH(inst + 12);
    if (!kinds || index >= nkinds) return false;
    const u32 kind = kinds + index * 40;
    u32 model = 0, lod = 0;
    while (lod < 3 && !(model = LW(kind + 20 + lod * 4))) lod++;
    if (!model) return false;
    const bool in_place = (LH(inst + 14) & 512) != 0;
    if (!in_place && (s8)LB(kind + 32 + lod)) return false;
    const u32 solid = LW(model + 12);
    const s32 strips = solid ? (s32)(s16)LH(solid + 52) : 0;
    u32 strip = solid ? LW(solid + 176) : 0;
    if (strips <= 0 || !strip) return false;
    s.solid = solid;
    float m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, t[3] = {0, 0, 0};
    if (!in_place) {
        for (u32 i = 0; i < 9; i++) m[i] = (float)(s32)(s16)LH(inst + 28 + i * 2) * (1.0f / 16384.0f);
        for (u32 i = 0; i < 3; i++) t[i] = ee_float(LW(inst + 16 + i * 4));
    }
    static thread_local u32 vu[VU_QUADS][4];
    for (s32 k = 0; k < strips; k++, strip += 64) {
        memset(vu, 0, sizeof vu);
        if (!unpack_strip(LW(strip + 8), LH(strip + 12), vu)) continue;
        const u32 n = vu[0][0] & 0xff, loops = vu[0][1] & 0xff;
        if (n < 3 || n > 30) continue;
        const u32 base = (u32)(s.v.size() / 3);
        for (u32 v = 0; v < n; v++) {
            const u32 g = 2 + 3 * (v / 4), l = v % 4;
            float p[3];
            memcpy(&p[0], &vu[g][l], 4), memcpy(&p[1], &vu[g + 1][l], 4), memcpy(&p[2], &vu[g + 2][l], 4);
            for (u32 c = 0; c < 3; c++) s.v.push_back(p[0] * m[c] + p[1] * m[3 + c] + p[2] * m[6 + c] + t[c]);
        }
        bool adc[30];
        strip_adc(vu, loops, n, adc);
        for (u32 v = 2; v < n; v++)
            if (!adc[v]) s.tri.push_back(base + v - 2), s.tri.push_back(base + v - 1), s.tri.push_back(base + v);
    }
    return !s.tri.empty();
}

// the top of a shape over a grid: the highest point of its triangles over each cell's middle (-inf where it has none)
static void far_tops(const FarShape &s, double x0, double y0, int nx, int ny, double cell, std::vector<float> &top)
{
    for (size_t k = 0; k + 2 < s.tri.size(); k += 3) {
        const float *a = &s.v[(size_t)s.tri[k] * 3], *b = &s.v[(size_t)s.tri[k + 1] * 3], *c = &s.v[(size_t)s.tri[k + 2] * 3];
        const double lox = std::min({a[0], b[0], c[0]}), hix = std::max({a[0], b[0], c[0]});
        const double loy = std::min({a[1], b[1], c[1]}), hiy = std::max({a[1], b[1], c[1]});
        const int i0 = std::max(0, (int)ceil((lox - x0) / cell - 0.5)), i1 = std::min(nx - 1, (int)floor((hix - x0) / cell - 0.5));
        const int j0 = std::max(0, (int)ceil((loy - y0) / cell - 0.5)), j1 = std::min(ny - 1, (int)floor((hiy - y0) / cell - 0.5));
        if (i0 > i1 || j0 > j1) continue;
        const double d = ((double)b[1] - c[1]) * ((double)a[0] - c[0]) + ((double)c[0] - b[0]) * ((double)a[1] - c[1]);
        if (fabs(d) < 1e-9) continue;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                const double px = x0 + (i + 0.5) * cell, py = y0 + (j + 0.5) * cell;
                const double l1 = (((double)b[1] - c[1]) * (px - c[0]) + ((double)c[0] - b[0]) * (py - c[1])) / d;
                const double l2 = (((double)c[1] - a[1]) * (px - c[0]) + ((double)a[0] - c[0]) * (py - c[1])) / d;
                const double l3 = 1 - l1 - l2;
                if (l1 < -1e-6 || l2 < -1e-6 || l3 < -1e-6) continue;
                float &to = top[(size_t)j * (size_t)nx + (size_t)i];
                to = std::max(to, (float)(l1 * a[2] + l2 * b[2] + l3 * c[2]));
            }
    }
}

struct FarNear {
    u32 header, inst;
    s16 box[6];
    u8 hide;                                // its exclude bits (the flags' low byte but 0x10)
};

// Each far object still drawn (copy 0) against the near ones (above): 2 vertex for vertex, 3 a coarse copy of the near ground.
static void far_other_models(const std::vector<FarNear> &near, int &same, int &ground, std::string &names)
{
    std::unordered_map<u32, FarShape> shapes;           // the near ones', by the instance, made once
    std::vector<const FarShape *> with;
    std::unordered_set<u64> at;
    std::vector<float> top_far, top_near;
    FarShape mine;
    auto key = [](const float *p, s64 dx, s64 dy, s64 dz) {
        return ((u64)((s64)llround(p[0] * 100.0) + dx) & 0x1fffff) | (((u64)((s64)llround(p[1] * 100.0) + dy) & 0x1fffff) << 21) |
               (((u64)((s64)llround(p[2] * 100.0) + dz) & 0x1fffff) << 42);
    };
    for (u32 n = 100; n < 300; n++) {
        std::vector<u8> &copy = g_far.copy[n];
        const u32 h = LW(0x2f8fe8 + n * 4);
        if (copy.empty() || !h) continue;
        const u32 instances = LW(h + 28);
        for (u32 i = 0; i < (u32)copy.size(); i++) {
            if (copy[i]) continue;
            const u32 inst = instances + i * 48;
            s16 box[6];
            for (u32 k = 0; k < 6; k++) box[k] = (s16)LH(inst + k * 2);
            const u8 hide = (u8)(LH(inst + 14) & 0xef);
            with.clear();
            for (const FarNear &q : near) {
                if (q.box[3] < box[0] || q.box[0] > box[3] || q.box[4] < box[1] || q.box[1] > box[4] || q.box[5] < box[2] - 20 ||
                    q.box[2] > box[5] + 20 || (q.hide & ~hide))
                    continue;
                auto it = shapes.find(q.inst);
                if (it == shapes.end()) {
                    it = shapes.emplace(q.inst, FarShape()).first;
                    far_shape(q.header, q.inst, it->second);
                }
                if (!it->second.tri.empty()) with.push_back(&it->second);
            }
            if (with.empty() || !far_shape(h, inst, mine)) continue;
            // vertex for vertex
            at.clear();
            for (const FarShape *w : with)
                for (size_t k = 0; k + 2 < w->v.size(); k += 3) at.insert(key(&w->v[k], 0, 0, 0));
            bool all = true;
            for (size_t k = 0; k + 2 < mine.v.size() && all; k += 3) {
                bool found = false;
                for (s64 dz = -1; dz <= 1 && !found; dz++)
                    for (s64 dy = -1; dy <= 1 && !found; dy++)
                        for (s64 dx = -1; dx <= 1 && !found; dx++) found = at.count(key(&mine.v[k], dx, dy, dz)) != 0;
                all = found;
            }
            if (all) {
                copy[i] = 2, same++;
                continue;
            }
            // the top, cell by cell: 1 m cells, 2 m for the largest, the box and 2 m round it
            double cell = (box[3] - box[0] > 600 || box[4] - box[1] > 600) ? 2.0 : 1.0;
            int nx, ny;
            for (;;) {
                nx = (int)((box[3] - box[0] + 4) / cell) + 1, ny = (int)((box[4] - box[1] + 4) / cell) + 1;
                if ((s64)nx * ny <= 4000000) break;
                cell *= 2;
            }
            const double x0 = box[0] - 2.0, y0 = box[1] - 2.0;
            top_far.assign((size_t)nx * ny, -INFINITY);
            top_near.assign((size_t)nx * ny, -INFINITY);
            far_tops(mine, x0, y0, nx, ny, cell, top_far);
            for (const FarShape *w : with) far_tops(*w, x0, y0, nx, ny, cell, top_near);
            size_t cells = 0, close = 0, under = 0;
            for (size_t k = 0; k < top_far.size(); k++) {
                if (!std::isfinite(top_far[k])) continue;
                cells++;
                if (!std::isfinite(top_near[k])) continue;
                const float dz = top_near[k] - top_far[k];
                close += fabsf(dz) <= 2.0f;
                under += dz > 0.5f;
            }
            if (cells && close * 10 >= cells * 4 && under * 10 >= cells * 2) {
                copy[i] = 3, ground++;
                if (names.size() < 200) {
                    char name[25] = {};
                    memcpy(name, host(mine.solid + 16), 24);
                    names += names.empty() ? "" : ", ";
                    names += name;
                    char share[48];
                    snprintf(share, sizeof share, " in far %u, %d %% within 2 m, %d %% under", n, (int)(close * 100 / cells), (int)(under * 100 / cells));
                    names += share;
                }
            }
        }
    }
}

// the zones and the loaded sections, read again once a frame; the table made again when they change (a track loaded)
static void far_scenery_frame(u32 gp)
{
    if (g_far_frame == g_frame_no) return;
    g_far_frame = g_frame_no;
    u64 sig = 1469598103934665603ull;
    auto mix = [&](u32 v) { sig = (sig ^ v) * 1099511628211ull; };
    for (u32 n = 0; n < 300; n++) {
        const u32 h = LW(0x2f8fe8 + n * 4);
        mix(h);
        if (h) mix(LW(h + 32));
    }
    // VisibleSection (gp-22064, a list the zone finder 0x14f2b0 keeps in the order of use): the sum, as the order changes
    u32 zones = 0, zone_sum = 0;
    const u32 head = gp - 22064;
    for (u32 z = LW(head); z && z != head && zones < 4096; z = LW(z), zones++) zone_sum += z ^ LW(z + 24);
    mix(zones), mix(zone_sum);
    if (sig == g_far.sig) return;
    g_far.sig = sig;
    memset(g_far.listed, 0, sizeof g_far.listed);
    for (auto &v : g_far.copy) v.clear();
    zones = 0;
    for (u32 z = LW(head); z && z != head && zones < 4096; z = LW(z), zones++) {
        const s32 count = std::min<s32>((s32)LW(z + 24), 64);
        for (s32 i = 0; i < count; i++) {
            const s32 n = (s32)(s16)LH(z + 28 + (u32)i * 2);
            if (n >= 100 && n < 300) g_far.listed[n] = true;
        }
    }
    // an object by its first model's name, its flags but 0x10 (set while the game plays: a plant shaking, a thing knocked over)
    // and its place (+16), kept by the metre square it stands in
    struct Placed {
        u32 name, flags;
        float x, y, z;
        bool ok;                            // a place to compare (a finite one)
    };
    auto read = [](u32 header, u32 inst) {
        const u32 kinds = LW(header + 20), nkinds = LW(header + 24);
        const u32 kind = (u32)(s32)(s16)LH(inst + 12);
        Placed p;
        p.name = kinds && kind < nkinds ? LW(kinds + kind * 40) : 0;
        p.flags = LH(inst + 14) & ~0x10u;
        p.x = ee_float(LW(inst + 16)), p.y = ee_float(LW(inst + 20)), p.z = ee_float(LW(inst + 24));
        p.ok = fabsf(p.x) < 1e6f && fabsf(p.y) < 1e6f && fabsf(p.z) < 1e6f;       // (false for a NaN too)
        return p;
    };
    auto square = [](const Placed &p, s32 dx, s32 dy) {
        u64 k = 1469598103934665603ull;
        for (u32 v : {p.name, p.flags, (u32)((s32)floorf(p.x) + dx), (u32)((s32)floorf(p.y) + dy)}) k = (k ^ v) * 1099511628211ull;
        return k;
    };
    std::unordered_map<u64, std::vector<Placed>> seen;
    auto add = [&](const Placed &p) {
        if (p.ok) seen[square(p, 0, 0)].push_back(p);
    };
    auto twin = [&](const Placed &p) {
        if (!p.ok) return false;
        for (s32 dy = -1; dy <= 1; dy++)
            for (s32 dx = -1; dx <= 1; dx++) {
                const auto it = seen.find(square(p, dx, dy));
                if (it == seen.end()) continue;
                for (const Placed &q : it->second)
                    if (q.name == p.name && q.flags == p.flags && fabsf(q.x - p.x) <= 1.0f && fabsf(q.y - p.y) <= 1.0f && fabsf(q.z - p.z) <= 15.0f)
                        return true;
            }
        return false;
    };
    int near_objects = 0, far_sections = 0, far_listed = 0, far_objects = 0, far_copies = 0;
    std::vector<Placed> mine;
    std::vector<FarNear> near_refs;
    for (u32 n = 0; n < 300; n++) {
        const u32 h = LW(0x2f8fe8 + n * 4);
        if (!h) continue;
        if (n >= 100) far_sections++;
        if (n >= 100 && !g_far.listed[n]) continue;
        const u32 instances = LW(h + 28), count = std::min<u32>(LW(h + 32), 65536);
        if (!instances) continue;
        if (n < 100) {
            for (u32 i = 0; i < count; i++) add(read(h, instances + i * 48));
            near_objects += (int)count;
            // (the sections the port adds on the far views: the far objects that copy them under another model, below)
            if (n < 90)
                for (u32 i = 0; i < count; i++) {
                    FarNear q{h, instances + i * 48, {}, (u8)(LH(instances + i * 48 + 14) & 0xef)};
                    for (u32 k = 0; k < 6; k++) q.box[k] = (s16)LH(q.inst + k * 2);
                    near_refs.push_back(q);
                }
            continue;
        }
        // against the sections before it only: a section's own two of a kind at one place are the game's
        far_listed++;
        std::vector<u8> &copy = g_far.copy[n];
        copy.assign(count, 0);
        mine.clear();
        for (u32 i = 0; i < count; i++) {
            mine.push_back(read(h, instances + i * 48));
            copy[i] = twin(mine.back());
            far_copies += copy[i];
        }
        for (const Placed &p : mine) add(p);
        far_objects += (int)count;
    }
    fprintf(g_hle_log, "scenery: far sections: %d loaded, %d listed by the %u zones; %d near objects, %d far ones listed, %d of them drawn by another "
                       "section (left out on the players' views above the PS2's distance)%s\n", far_sections, far_listed, zones, near_objects, far_objects,
            far_copies, g_far_off ? "; HP2_FARZONES=0: the camera's zone" : "");
    if (g_far_ground_off) {
        fprintf(g_hle_log, "scenery: far objects that are near ones under another model: drawn (HP2_FARGROUND=0)\n");
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    int same = 0, ground = 0;
    std::string names;
    far_other_models(near_refs, same, ground, names);
    fprintf(g_hle_log, "scenery: far objects that are near ones under another model: %d vertex for vertex, %d coarse copies of the near ground%s%s%s "
                       "(left out on the same views; HP2_FARGROUND=0 off); %.1f ms\n", same, ground, names.empty() ? "" : " (", names.c_str(),
            names.empty() ? "" : ")", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

// a far section's object drawn by another section, on the view that takes the far sections whole
static inline bool far_copy(u32 cull, u32 header, u32 index)
{
    if (!cull || cull != g_far_view) return false;
    const u32 n = LW(header + 8);
    return n >= 100 && n < 300 && index < g_far.copy[n].size() && g_far.copy[n][index];
}

// A visible zone lists the sections that can be seen from it at the PS2's distance. With more, all the near ones that are loaded
// (0x2f8fe8, by number) go through the frustum and the size, and the far ones any zone lists (the far scenery above).
void HOOK_WhatSectionsShouldWeDraw__20GrandSceneryCullInfoPsiP15SceneryCullInfo(Ctx &c, void (*orig)(Ctx &))
{
    const u32 out = c.r[5].w[0], info = c.r[7].w[0], gp = c.r[28].w[0];
    const int max = (int)c.r[6].w[0];
    orig(c);
    g_far_view = 0;
    // (and on a picture wider than 16:9, whatever the distance: the zone's list is what the PS2's view could see from it, and a
    // view twice as wide looks past its sides; the user, 2026-11-17: the sides drawn as the draw distance draws the far)
    const bool ultrawide = pc_racing() && native_narrow() < 0.74f;
    if ((g_cfg.draw_distance == 100 && !ultrawide) || !player_view(info)) return;
    int count = (int)c.r[2].w[0];
    bool listed[300] = {};
    for (int i = 0; i < count; i++) {
        const int n = (int)(s16)LH(out + (u32)i * 2);
        if (n >= 0 && n < 300) listed[n] = true;
    }
    for (int n = 0; n < 90 && count < max; n++)
        if (!listed[n] && LW(0x2f8fe8 + (u32)n * 4)) {
            SH(out + (u32)count * 2, (u16)n);
            listed[n] = true;
            count++;
        }
    if (!g_far_off) {
        far_scenery_frame(gp);
        for (int n = 100; n < 300 && count < max; n++)
            if (!listed[n] && g_far.listed[n] && LW(0x2f8fe8 + (u32)n * 4)) {
                SH(out + (u32)count * 2, (u16)n);
                count++;
            }
        g_far_view = info;
    }
    c.r[2].d[0] = (u64)(s64)count;
}

// ---- the scenery's draw table ------------------------------------------------------------------
// What the culling keeps of the scenery goes into one table for all the views, SceneryDrawInfoTable at 0x2f0ca8 up to 0x2f8fe8: 4200
// entries of 8 bytes. DoCulling hands it to the views in turn, the player's first, the mirror's after; DrawAScenery adds nothing once a
// view's pCurrentDrawInfo (+140 of its SceneryCullInfo) reaches pTopDrawInfo (+144). The PS2's distance fitted. The draw distance and the
// most detailed models let the player's view take all of it in the thicker places, and the mirror kept only its sky (which is not
// scenery): no road, no objects. So the first view of a frame starts the table again in the PC's memory past 32 MB, with room for a
// million entries, and each next view goes on where the last stopped, as in DoCulling; StuffScenery reads each view's own first..current.
static const u32 kOldDrawTable = 0x2f0ca8, kDrawTableOff = 0x0C000000, kDrawTableEntries = 1u << 20;
static u32 g_draw_table_peak;

// ---- a view's culling by the port's own code, its sections on the workers ------------------------------
// CullView (0x150b10) asks WhatSectionsShouldWeDraw for the view's sections and walks each one's tree of boxes (TreeCull, 0x150378):
// a box wholly out of sight is dropped with all under it, an object in sight goes through DrawAScenery (0x14fe18), which measures
// its size on the screen, picks its level of detail and adds it to the view's table of what to draw, with a matrix from the frame's
// memory. The sections do not depend on one another, and all the deciding (the boxes, the sizes, the levels) only reads: so the
// sections of a player's view are decided by the workers, each into a list of its own, and then the game's thread adds the lists to
// the table one after another in the sections' order, taking the matrices from the frame's memory as it goes. The table and the
// memory are then what the game's own walk leaves, to the byte (HP2_CULLCHECK=<n>: every n-th view is culled both ways and the
// whole memory compared). The other views (the mirror, the six of the reflections: a few dozen objects) are decided the same way
// on the game's thread. HP2_NOCULLNATIVE=1: the game's walk, as it was.
u32 hot_classify_aabb(const float lo[3], const float hi[3], u32 matrix);
void F_00150950(Ctx &c);                    // GrandSceneryCullInfo::WhatSectionsShouldWeDraw(out, max, cull info)

struct CullKept {
    u32 inst, model_state;                  // the SceneryInstance, and the table's first word: the model's address + 1 or 2
    u8 how;                                 // 0 drawn where it stands; 1 with its own matrix; 2 with a facade's (CreateFacadeMatrix)
};
struct CullSection {
    u32 header;
    std::vector<CullKept> kept;
};
static std::vector<CullSection> g_cull_sections;
static Ctx g_cull_ctx[16];                  // a worker's registers for the game's vector arithmetic: one a slot of jobs_run

// One section: TreeCull's walk and DrawAScenery's decisions, into s.kept in the game's order. w is the caller's own registers.
static void cull_section(Ctx &w, CullSection &s, u32 cull, u32 h_bits, bool max_detail)
{
    const u32 header = s.header, tree = LW(header + 36), instances = LW(header + 28), kinds = LW(header + 20);
    const u32 hide = LW(cull + 132);
    // a far section's objects that another section draws (the far scenery, far_copy)
    const u32 number = LW(header + 8);
    const std::vector<u8> *copies = cull == g_far_view && number >= 100 && number < 300 && !g_far.copy[number].empty() ? &g_far.copy[number] : nullptr;
    s.kept.clear();
    u32 nodes[128];
    u8 states[128];
    int top = 0;
    nodes[0] = tree;
    states[0] = 1;
    top = 1;
    while (top) {
        top--;
        const u32 node = nodes[top];
        u32 state = states[top];
        if (state == 1) {
            float lo[3], hi[3];
            for (u32 i = 0; i < 3; i++) lo[i] = (float)(s32)(s16)LH(node + i * 2), hi[i] = (float)(s32)(s16)LH(node + 6 + i * 2);
            state = hot_classify_aabb(lo, hi, cull + 64) & 255;
        }
        if (!state) continue;
        const s32 count = (s32)(s16)LH(node + 12);
        for (s32 i = 0; i < count; i++) {
            const s32 child = (s32)(s16)LH(node + 14 + (u32)i * 2);
            if (child < 0) {
                if (top < 128) {
                    nodes[top] = tree + (u32)((s32)(s16)(-child) * 24);
                    states[top] = (u8)state;
                    top++;
                }
                continue;
            }
            // DrawAScenery(header, child, cull, state)
            if (copies && (size_t)child < copies->size() && (*copies)[(size_t)child]) continue;
            const u32 inst = instances + (u32)child * 48;
            u32 st = state;
            if (st == 1) {
                float lo[3], hi[3];
                for (u32 k = 0; k < 3; k++) lo[k] = (float)(s32)(s16)LH(inst + k * 2), hi[k] = (float)(s32)(s16)LH(inst + 6 + k * 2);
                st = hot_classify_aabb(lo, hi, cull + 64);
                if (!st) continue;
            }
            const u32 kind = kinds + (u32)((s32)(s16)LH(inst + 12) * 40);
            const u32 flags = (u32)(s32)(s16)LH(inst + 14);
            if (flags & hide & 255) continue;
            // the way from the camera to the object, along the view and in length: the game's statements, on this thread's registers.
            // (The game stores vf3 on its stack after the subtraction and reads it back: the same value, so not here.)
            op_lqc2(w, 1, cull + 160);
            op_lqc2(w, 3, inst + 16);
            w.f[1].u = LW(kind + 36);
            VU_vsub(w, 0x4be118ecu);
            w.f[0].u = 0x40800000u;
            op_lqc2(w, 2, cull + 176);
            FPU_add_s(w, 2, 1, 0);
            VU_vmul(w, 0x4bc218aau);
            VU_vaddy(w, 0x4b021041u);
            VU_vaddz(w, 0x4b020842u);
            FPU_neg_s(w, 1, 2, 0);
            w.f[0].u = ee_bits(w.vf[1].f[0]);
            FPU_c_lt_s(w, 0, 0, 1);
            s32 pixels = 0;
            if (!(w.fcr31 & FCR31_C)) {
                VU_vmul(w, 0x4bc3186au);
                VU_vaddy(w, 0x4b010881u);
                VU_vaddz(w, 0x4b011082u);
                pixels = das_pixels(w.vf[2].f[0], ee_float(w.f[2].u), ee_float(h_bits));
            }
            if (pixels < 2) continue;
            // the first of the three models the object is large enough for, and has. Level of Detail at Maximum: the first model at
            // any size, where the kind has one (HOOK_DrawAScenery sets its FarClipSize[0] to 0 for the call)
            const s32 far0 = max_detail && LW(kind + 20) ? 0 : (s32)(s16)LH(kind + 12);
            u32 model = 0;
            s32 lod = -1;
            if (!(pixels < far0) && LW(kind + 20)) {
                model = LW(kind + 20);
                lod = 0;
            } else {
                for (s32 k = 1; k < 3; k++) {
                    if (pixels < (s32)(s16)LH(kind + 12 + (u32)k * 2)) continue;
                    const u32 m = LW(kind + 20 + (u32)k * 4);
                    if (!m) continue;
                    model = m;
                    lod = k;
                    break;
                }
            }
            if (!model) continue;
            const u8 how = (LH(inst + 14) & 512) ? 0 : (s8)LB(kind + (u32)lod + 32) ? 2 : 1;
            s.kept.push_back({inst, model + st, how});
        }
    }
}

// What DrawAScenery writes for an object it keeps: its matrix in the frame's memory and its place in the view's table. On the game's
// thread, in the game's order. sp: scratch on the game's stack, as DrawAScenery's own frame.
static void cull_keep(Ctx &c, u32 cull, const CullKept &k, u32 sp)
{
    const u32 gp = c.r[28].w[0], inst = k.inst;
    auto less = [](u32 a, u32 b) { return (u64)(s64)(s32)a < (u64)(s64)(s32)b; };
    if (k.how == 0) {
        const u32 slot = LW(cull + 140);
        if (less(slot, LW(cull + 144))) {
            SW(cull + 140, slot + 8);
            SW(slot, k.model_state);
            SW(slot + 4, 0);
        }
        return;
    }
    const u32 pos = LW(gp - 19388), top = pos + 64;
    if (!less(top, LW(gp - 19384))) {       // FRAME_MALLOC's failure
        const u32 failed = LW(gp - 19368);
        SW(gp - 19372, 1);
        SW(gp - 19368, failed + 64);
        return;
    }
    SW(gp - 19388, top);
    const u32 matrix = pos;
    if (k.how == 2) {
        op_lqc2(c, 1, inst + 16);
        SQ(sp, c.vf[1].q);
        rs_arg(c, 4, matrix);
        rs_arg(c, 5, sp);
        rs_arg(c, 6, cull + 160);
        c.r[31].d[0] = 0x1500d0;
        F_0014fda8(c);
    } else {
        const float unit = ee_float(0x38800000u);       // 2^-14
        for (u32 row = 0; row < 3; row++) {
            SW(matrix + row * 16 + 12, 0);
            for (u32 col = 0; col < 3; col++)
                SW(matrix + row * 16 + col * 4, ee_bits(ee_mul((float)(s32)(s16)LH(inst + 28 + row * 6 + col * 2), unit)));
        }
    }
    op_lqc2(c, 1, inst + 16);
    SQ(matrix + 48, c.vf[1].q);
    SW(matrix + 60, 0x3f800000u);
    if ((u32)(s32)(s16)LH(inst + 14) & LW(cull + 132) & 256) SW(matrix + 56, ee_bits(ee_add(ee_float(LW(matrix + 56)), 2.0f)));
    const u32 slot = LW(cull + 140);
    if (less(slot, LW(cull + 144))) {
        SW(cull + 140, slot + 8);
        SW(slot + 4, matrix);
        SW(slot, k.model_state);
    }
}

static u64 g_cull_views, g_cull_parallel, g_cull_sections_n, g_cull_kept;

// ---- which strips of the scenery's models are in sight, worked out ahead by the workers ----------------
// StuffScenery (0x150eb8) goes through the view's table of what to draw and renders each model (eModel::Render, 0x10dc80), and
// Render first asks DetermineVisibleStrips (0x10d390) which of the model's strips are in sight: the model's box against the view,
// and where the box is across the view's edge, each strip's own box (CullVisibleStrips, 0x10cf50). The answer is a table of runs of
// strips at 0x2d0c80, {first strip, class, count}, ended by a zero, which RenderStrips reads at once. The table is one for the
// whole game, so the game's own function cannot run for two models at a time; but the answer depends on nothing but the model, its
// matrix and the view. So before StuffScenery starts, the answers for its models are worked out by the workers into lists of
// their own, and DetermineVisibleStrips, when the game calls it, copies the model's list into the table.
// Only the plain way through the function is taken over: no rigid or vertex animation, no back-face cone (the solid's flag 0x1000,
// which goes through fInvertMatrix), the model not known to be wholly in sight (that way is two stores). Any other model, and any
// call not found here, goes to the game's function. HP2_VISCHECK=1: the game's function runs as well, every time, and its table
// is compared with the list. HP2_NOVISAHEAD=1: the game's function alone.
u32 hot_classify_aabb_host(const float lo[3], const float hi[3], const float matrix[16]);
void hot_mul_matrix(float out[16], u32 a_addr, u32 b_addr);

struct VisAhead {
    u32 model, matrix;                      // what DetermineVisibleStrips is called with
    u32 first, count;                       // its runs, in its worker's g_vis_runs
    u8 slot;
    u8 result;                              // what the function returns: 1 when it leaves a table (even an empty one)
    bool ready;
};
struct VisRun {
    u32 strip;
    u16 klass, count;
};
static std::vector<VisAhead> g_vis;
static std::vector<VisRun> g_vis_runs[16];
static size_t g_vis_at;                     // the next one StuffScenery is to ask for
static bool g_vis_on;                       // inside StuffScenery, with answers ready
static u64 g_vis_used, g_vis_missed, g_vis_checked, g_vis_bad;

static void vis_ahead(VisAhead &v, u32 view, int slot)
{
    std::vector<VisRun> &runs = g_vis_runs[slot];
    v.slot = (u8)slot;
    v.first = (u32)runs.size();
    v.count = 0;
    v.result = 0;
    const u32 solid = LW(v.model + 12);
    float lo[3], hi[3], screen[16];
    memcpy(lo, host(solid + 64), 12);
    memcpy(hi, host(solid + 80), 12);
    hot_mul_matrix(screen, v.matrix, LW(view + 80));        // CalculateLocalToScreenClip
    u32 klass = hot_classify_aabb_host(lo, hi, screen);
    if (klass == 1) {
        float clip[16];
        hot_mul_matrix(clip, v.matrix, LW(view + 72));       // CalculateLocalToClip
        klass = hot_classify_aabb_host(lo, hi, clip);
    }
    const s32 n = (s32)(s16)LH(solid + 52);
    if (klass == 2) {
        // SetAllStripsVisible: one run of them all
        runs.push_back({n ? LW(solid + 176) : 0, 2, (u16)n});
        v.result = 1;
    } else if (klass == 1) {
        // CullVisibleStrips: each strip's box against the screen's matrix; a strip across the edge is of the caller's class, 1.
        // (The game's loop means to join strips of one class into a run and never does: a run a strip.)
        u32 strip = LW(solid + 176);
        for (s32 i = 0; i < n; i++, strip += 64) {
            float slo[3], shi[3];
            memcpy(slo, host(strip + 16), 12);
            memcpy(shi, host(strip + 32), 12);
            const u32 c = hot_classify_aabb_host(slo, shi, screen);
            if (c) runs.push_back({strip, (u16)c, 1});
        }
        v.result = 1;
    }
    v.count = (u32)runs.size() - v.first;
    v.ready = true;
}

// ---- the scenery handed out by the port's own loop, the models' strips worked out by the workers (change 2, 2026-11-24) ----------
// StuffScenery (0x150eb8) goes through a view's draw table, an entry a model: a light context made for a lit one, then eModel::Render,
// which asks which strips are in sight (DetermineVisibleStrips) and hands them to the lists (RenderStrips). Three thousand models a
// frame, one after another on the game's thread, though what a model hands out depends on nothing the others do.
// So the loop is the port's here, in three steps. The table is read (the models that can be done this way: no animation, no back
// face cone, no replaced textures). Then the workers make each model's plan, reading only: the strips in sight, as vis_ahead does,
// and what render_strips_native would do with each, as items in the strips' order: a run of strips known by their address (the
// direct output's, with its ranges of the vertex cache), a strip not known yet, an alpha strip. Then the game's thread goes through
// the table as the game does, makes the light contexts, and for a planned model puts the plan's items into the lists: the list of
// each item's texture, the state's nodes, the node. Everything the game's memory gets is what the game's loop with the direct output
// leaves there, to the byte (HP2_STUFFCHECK=<n>: every n-th call is done both ways on the same memory and compared whole).
// The other models (animated ones, a few) go through the game's eModel::Render where they stand in the table.
// HP2_SCENERY=0: the game's loop. HP2_THREADS=0 or a short table: the plans are made on the game's thread, by the same code.
void F_0010dc80(Ctx &c);                    // eModel::Render(matrix, light context, flags)
void F_0010dbd0(Ctx &c);                    // eModel::SetupRigidAnimation(matrix)
void F_0010db70(Ctx &c);                    // eModel::SetupVertexAnimation
void F_00126220(Ctx &c);                    // fInvertMatrix(out, in)
void F_0011b2c0(Ctx &c);                    // eMulVector(out, matrix, vector)
void F_00115978(Ctx &c);                    // elSetupLightContext(context, matrix, world lights, view's position, view)

enum { PLAN_RUN, PLAN_STRIP, PLAN_ALPHA };
struct PlanItem {
    u8 kind;
    u16 parameter;                          // the node's
    u32 info, material;                     // the strips' TextureInfo and eLightMaterial
    u32 strip, data, qwords;                // a strip of its own: its record, its packet
    DirectRun run;                          // a run: range0 and strip0 are places in the slot's arrays
};
struct PlanSlot {                           // a worker's own, or the game's thread's
    std::vector<PlanItem> items;
    std::vector<NativeRange> ranges;
    std::vector<RunStrip> strips;
    std::vector<VisRun> vis;
    std::vector<u32> cone;                  // the objects' cone bits (obj_plan, cone_bits)
};
struct ScModel {
    u32 model, matrix, flags;               // the table's entry: the matrix 0 is the world's own, the flags eModel::Render's
    bool lit, planned;
    u8 result;                              // DetermineVisibleStrips's
    u16 slot;
    u32 item0, items, vis0, vis_n, strips;
    // the world's objects by the card (obj_pick): its model in the registry (+1; 0: the lists' way), its alpha strips the lists'
    // (plan_model takes those alone), the game's test of its box (0 out of sight, 1 across the edge, 2 wholly in sight) and the
    // matrix its strips' boxes go against
    u32 obj;
    bool alpha_only;
    u8 obj_class;
    float screen[16];
    // stage 4's end (2026-12-11 23:45, stuff_scenery_native's step 1): what eModel::Render does before its test, done by the port.
    // anim_local: the strips' matrix the game's SetupRigidAnimation made this frame (0: the table's); cone: the model's strips have
    // a back-face cone, cone_d the view's way in the model's space and cone_lim0 90 less half the view's angle (the game's
    // BackfaceCullVisibleStrips's numbers); cone0 / cone_n: the object's bits in its slot's cone (obj_plan); moves: an object whose
    // matrix moved since the frame before, drawn halfway between frames by the card (obj_moved's), mid: that halfway matrix
    u32 anim_local;
    bool cone, moves;
    float cone_d[3], cone_lim0;
    u32 cone0, cone_n;
    float mid[16];
};
// the matrix a model's strips go with: the one the game's SetupRigidAnimation made, else the table's, else the world's
static inline u32 sc_local(const ScModel &m) { return m.anim_local ? m.anim_local : m.matrix ? m.matrix : 0x2dc380u; }

// bASin (0x25a748) on the host, step for step as the game's (the cone test is the workers' and plan_model's: no game code there)
static u32 basin_host(float x)
{
    bool neg = false;
    if (EE_LT(x, 0.0f)) {                   // (-0 is not below 0)
        x = ee_float(ee_bits(x) ^ 0x80000000u);
        neg = true;
    }
    if (EE_LE(1.0f, x)) return neg ? 49152u : 16384u;
    const float fx = ee_mul(x, 65536.0f);
    const s32 r3 = fx >= 2147483647.0f ? 0x7fffffff : fx <= -2147483648.0f ? (s32)0x80000000 : (s32)fx;
    s32 r4 = 32768, r5 = 32768, r6 = 0;
    if (r3 >= r4) {
        r4 >>= 1;
        for (;;) {
            r5 += r4;
            const bool less = r3 < r5;
            r6++;
            if (less || r6 >= 11) break;
            r4 >>= 1;
        }
    }
    r5 -= r4;
    const s32 t3 = (s32)(r3 - r5) >> ((11 - r6) & 31);
    const s32 prod = (s32)((s64)t3 * (s64)(r4 >> 4));
    float f0 = ee_mul((float)(s32)(prod + r5), 1.0f / 65536.0f);
    const u32 at = 0x320000u - 576u + (u32)((((r6 << 4) + t3)) << 3);
    float slope;
    const u32 bits = LW(at + 4);
    memcpy(&slope, &bits, 4);
    f0 = ee_mul(ee_mul(ee_sub(x, f0), slope), 65536.0f);
    const s32 add = f0 >= 2147483647.0f ? 0x7fffffff : f0 <= -2147483648.0f ? (s32)0x80000000 : (s32)f0;
    const u32 r = (u32)((s32)LH(at) + add) & 65535u;
    return neg ? (0u - r) & 65535u : r;
}

// BackFaceCullCone (0x10cdd8) on the host: is a strip with a back-face cone (its flags' 4096) in sight. d, lim0: the model's (ScModel);
// whole: BackfaceCullVisibleStrips's call for a model drawn all (the cone's angle read unsigned there, signed across the edge)
static bool cone_visible(u32 strip, const float d[3], float lim0, bool whole)
{
    const float unit = 1.0f / 16384.0f, deg = 0.0054931640625f;      // (0x38800000, 0x3bb40000: 360 / 65536)
    const float nx = ee_mul((float)(s32)(s16)LH(strip + 48), unit), ny = ee_mul((float)(s32)(s16)LH(strip + 50), unit);
    const float nz = ee_mul((float)(s32)(s16)LH(strip + 52), unit);
    const u32 raw = LH(strip + 54);
    const float lim = ee_sub(lim0, ee_mul((float)(whole ? (s32)raw : (s32)(s16)raw), deg));
    // (VU0's vmul, vaddy, vaddz: the products, then x + y, then + z)
    const float dot = ee_add(ee_add(ee_mul(nx, d[0]), ee_mul(ny, d[1])), ee_mul(nz, d[2]));
    const u32 angle = (16384u - basin_host(dot)) & 65535u;
    return !EE_LT(ee_mul((float)(s32)angle, deg), lim);
}

// an object's cone bits (NativeObjInst::cone): a bit a strip of its model, 1 where BackfaceCullVisibleStrips keeps it as far as the
// cone goes (a strip with none: 1)
static void cone_bits(ScModel &m, u32 solid, std::vector<u32> &out, bool whole)
{
    const s32 n = (s32)(s16)LH(solid + 52);
    m.cone0 = (u32)out.size();
    m.cone_n = n > 0 ? (u32)(n + 31) / 32 : 0;
    out.resize(out.size() + m.cone_n, 0u);
    u32 strip = LW(solid + 176);
    for (s32 i = 0; i < n; i++, strip += 64)
        if (!(LH(strip + 14) & 4096) || cone_visible(strip, m.cone_d, m.cone_lim0, whole)) out[m.cone0 + (u32)i / 32] |= 1u << (i & 31);
}
struct PlanEnv {
    u32 view, culling_off, opaque_off, default_material;
};
static std::vector<PlanSlot> g_plan;
static std::vector<ScModel> g_sc;
static u64 g_sc_calls, g_sc_models, g_sc_planned, g_sc_checked, g_sc_bad;
static const bool kSceneryDefault = true;   // on since 2026-11-24: the five demos in step, 455 calls the same as the game's loop to the byte

static bool scenery_on()
{
    static const bool on = getenv("HP2_SCENERY") ? atoi(getenv("HP2_SCENERY")) != 0 : kSceneryDefault;
    return on && direct_on();
}

// A model's plan. Reads the game's memory and the tables by address, writes its slot only.
static void plan_model(ScModel &m, const PlanEnv &env, int slot)
{
    PlanSlot &ps = g_plan[(size_t)slot];
    m.slot = (u16)slot;
    m.item0 = (u32)ps.items.size();
    m.vis0 = (u32)ps.vis.size();
    m.items = m.vis_n = m.strips = 0;
    m.result = 0;
    const u32 solid = LW(m.model + 12);
    const s32 n = (s32)(s16)LH(solid + 52);
    if (m.flags & 4) {
        if (m.cone) {
            // (stage 4, 23:45) DetermineVisibleStrips(.., 2) of a model with a back-face cone: BackfaceCullVisibleStrips(.., 2), each
            // strip its own run of class 2 where its cone keeps it
            u32 strip = LW(solid + 176);
            for (s32 i = 0; i < n; i++, strip += 64)
                if (!(LH(strip + 14) & 4096) || cone_visible(strip, m.cone_d, m.cone_lim0, true)) ps.vis.push_back({strip, 2, 1});
        } else {
            // DetermineVisibleStrips(.., 2): SetAllStripsVisible, one run of them all
            ps.vis.push_back({n ? LW(solid + 176) : 0, 2, (u16)n});
        }
        m.result = 1;
    } else {
        // DetermineVisibleStrips(.., 1), as vis_ahead has it
        const u32 matrix = sc_local(m);
        float lo[3], hi[3], screen[16], clip[16];
        memcpy(lo, host(solid + 64), 12);
        memcpy(hi, host(solid + 80), 12);
        hot_mul_matrix(screen, matrix, LW(env.view + 80));
        u32 klass = hot_classify_aabb_host(lo, hi, screen);
        if (klass == 1) {
            hot_mul_matrix(clip, matrix, LW(env.view + 72));
            klass = hot_classify_aabb_host(lo, hi, clip);
        }
        if (klass == 2) {
            ps.vis.push_back({n ? LW(solid + 176) : 0, 2, (u16)n});
            m.result = 1;
        } else if (klass == 1) {
            // (stage 4: a model with a back-face cone goes by BackfaceCullVisibleStrips(.., 1): its strips against the local-to-clip
            // matrix, each kept by its cone too; the rest by CullVisibleStrips, against the screen's)
            const float *against = m.cone ? clip : screen;
            u32 strip = LW(solid + 176);
            for (s32 i = 0; i < n; i++, strip += 64) {
                float slo[3], shi[3];
                memcpy(slo, host(strip + 16), 12);
                memcpy(shi, host(strip + 32), 12);
                const u32 c = hot_classify_aabb_host(slo, shi, against);
                if (c && (!m.cone || !(LH(strip + 14) & 4096) || cone_visible(strip, m.cone_d, m.cone_lim0, false))) ps.vis.push_back({strip, (u16)c, 1});
            }
            m.result = 1;
        }
    }
    m.vis_n = (u32)ps.vis.size() - m.vis0;
    if (!m.result) return;
    // RenderStrips, what it decides of each strip (render_strips_native, statement for statement; the flags here are 0 or 4, no blend)
    u32 mask = env.culling_off ? 256 : 0;
    if (!m.lit) mask |= 448;
    const u32 textures = LW(solid + 184), materials = LW(solid + 188);
    const s32 material_n = (s32)(s16)LH(solid + 174);
    for (u32 r = 0; r < m.vis_n; r++) {
        const VisRun run = ps.vis[m.vis0 + r];
        if (!run.strip) break;
        for (u32 k = 0; k < run.count; k++) {
            const u32 strip = run.strip + k * 64;
            m.strips++;
            if (k + 1 < run.count) __builtin_prefetch(strip_seen(LW(strip + 64 + 8)));
            const u32 info = LW(textures + ((u32)(s32)(s8)LB(strip) << 3) + 4);
            const u32 data = LW(strip + 8);
            const u32 strip_flags = LH(strip + 14), qwords = LH(strip + 12);
            const bool alpha = (s8)LB(info + 77) != 0;
            const u32 tex_bit = (s8)LB(info + 116) ? 4 : 0;
            if (strip_flags & 1024) continue;
            if (env.opaque_off && alpha) continue;
            if (m.alpha_only && !alpha) continue;       // (an object's: its other strips are the card's)
            u32 material = env.default_material;
            if (materials) {
                const s32 index = (s8)LB(strip + 31);
                if (index >= 0 && index < material_n) material = LW(materials + ((u32)index << 3) + 4);
            }
            const u32 parameter = (strip_flags | tex_bit | (run.klass == 1 ? 512 : 0)) & ~mask;
            PlanItem it = {};
            it.parameter = (u16)parameter;
            it.info = info;
            it.material = material;
            it.strip = strip;
            it.data = data;
            it.qwords = qwords;
            if (alpha) {
                it.kind = PLAN_ALPHA;
                ps.items.push_back(it);
                continue;
            }
            const StripSeen *seen = strip_seen(data);
            const u64 stamp = memwatch_stamp(data, qwords * 16);
            if (!(seen->fast && seen->data == data && seen->qwords == qwords && seen->generation == g_strip_generation && seen->stamp == stamp)) {
                it.kind = PLAN_STRIP;
                ps.items.push_back(it);
                continue;
            }
            PlanItem *last = ps.items.size() > m.item0 ? &ps.items.back() : nullptr;
            if (!last || last->kind != PLAN_RUN || last->info != info || last->material != material || last->parameter != (u16)parameter || last->run.strips >= 60000) {
                it.kind = PLAN_RUN;
                it.run.range0 = (u32)ps.ranges.size();
                it.run.strip0 = (u32)ps.strips.size();
                it.run.generation = g_strip_generation;
                ps.items.push_back(it);
                last = &ps.items.back();
            }
            DirectRun &out = last->run;
            const CachedStrip &at = seen->strip;
            if (out.ranges && ps.ranges.back().first + ps.ranges.back().count == at.base) {
                ps.ranges.back().count += at.count;
            } else {
                ps.ranges.push_back({at.base, at.count});
                out.ranges++;
            }
            ps.strips.push_back({data, qwords});
            out.strips++;
            out.tris += at.count;
            out.verts += at.n;
            out.min_a = std::min(out.min_a, at.min_a);
            out.sum += (stamp >> 32) + (u32)stamp;
        }
    }
    m.items = (u32)ps.items.size() - m.item0;
}

// A planned model into the lists: what DetermineVisibleStrips and RenderStrips leave in the game's memory for it.
static void replay_model(Ctx &c, const ScModel &m, u32 local_world, u32 light_context, u32 target_id, u32 view_matrix, u32 sp)
{
    const u32 gp = c.r[28].w[0];
    const PlanSlot &ps = g_plan[m.slot];
    // the table of the strips in sight, as RenderStrips leaves it: each run gone through, its count at 0
    const u32 table = 0x2d0c80;
    if (!m.result) {
        SW(table, 0);
        return;
    }
    const VisRun *vis = ps.vis.data() + m.vis0;
    for (u32 i = 0; i < m.vis_n; i++) {
        SW(table + i * 8, vis[i].strip);
        SH(table + i * 8 + 4, vis[i].klass);
        SH(table + i * 8 + 6, vis[i].strip ? 0 : vis[i].count);
    }
    SW(table + m.vis_n * 8, 0);
    const u32 alpha_list = 0x2c94a8 + target_id * 12, list_off = (target_id << 5) + 16;
    u32 last_active = 0;
    const PlanItem *items = ps.items.data() + m.item0;
    for (u32 i = 0; i < m.items; i++) {
        const PlanItem &it = items[i];
        const bool alpha = it.kind == PLAN_ALPHA;
        u32 active = LW(it.info + 152);
        if (!active) {
            g_rs_made++;
            rs_arg(c, 4, it.info);
            c.r[31].d[0] = 0x10df6c;
            F_00104df0(c);
            active = c.r[2].w[0];
        }
        u32 list = active + list_off;
        if (alpha) {
            c.r[31].d[0] = 0x10df84;
            F_00105158(c);
            const u32 key = c.r[2].w[0];
            if (key) {
                g_rs_alpha++;
                rs_arg(c, 4, sp);
                rs_arg(c, 5, it.strip + 16);
                rs_arg(c, 6, it.strip + 32);
                rs_arg(c, 7, local_world);
                rs_arg(c, 8, view_matrix);
                c.r[31].d[0] = 0x10dfa4;
                F_0010cbf8(c);
                const u32 tail = LW(alpha_list + 4), keys = LW(alpha_list + 8), depth = LW(sp);
                SW(tail, key);
                SW(key + 12, depth);
                SW(alpha_list + 8, keys + 1);
                list = LW(key + 4);
                SW(key + 8, active);
                SW(key, 0);
                SW(alpha_list + 4, key);
            } else {
                g_rs_no_key++;
                list = 0;
            }
        }
        if (!list) continue;
        if (active != last_active || alpha) {
            rs_set(gp, list, 16, 0x2c85f0, local_world, EDMA_SET_LOCAL_WORLD, 4, 840);
            if (light_context) rs_set(gp, list, 12, 0x2c85e0, light_context, EDMA_LIGHTCONTEXT, 18, 860);
            last_active = active;
        }
        rs_set(gp, list, 8, 0x2c85d0, it.material, EDMA_LIGHTMATERIAL, 4, 852);
        if (it.kind != PLAN_RUN) {
            rs_add_data(gp, list, EDMA_STRIP, it.data, it.qwords, it.parameter);
            continue;
        }
        // the run's other strips asked for the same material, each a call and a hit of SetLightMaterial's counters
        const u32 more = it.run.strips - 1;
        SW(0x2c85d0, LW(0x2c85d0) + more);
        SW(0x2c85d4, LW(0x2c85d4) + more);
        const RunStrip *strips = ps.strips.data() + it.run.strip0;
        if (rs_add_run(gp, list, (u32)g_runs.size(), it.run.strips, it.parameter)) {
            DirectRun run = it.run;
            run.range0 = (u32)g_run_ranges.size();
            run.strip0 = (u32)g_run_strips.size();
            g_run_ranges.insert(g_run_ranges.end(), ps.ranges.begin() + it.run.range0, ps.ranges.begin() + it.run.range0 + it.run.ranges);
            g_run_strips.insert(g_run_strips.end(), strips, strips + it.run.strips);
            g_runs.push_back(run);
            g_added_strips += it.run.strips;
            g_direct_strips += it.run.strips;
            g_direct_runs++;
        } else {
            for (u32 k = 0; k < it.run.strips; k++) rs_add_data(gp, list, EDMA_STRIP, strips[k].data, strips[k].qwords, it.parameter);
        }
    }
}

// ---- the world's objects by the card: the registry, the objects in sight, their jobs (native.h, NativeObjStrip) -------------------
// Stages 3 and 4 of the user's plan of 15:33 ("пункты 3 и 4 можешь сейчас сделать?", 2026-12-11). Before, every strip in sight of
// every model went into the game's lists as a node (replay_model: twelve thousand a frame), each read back into a draw of its own.
// Now a model of the scenery's tables that this loop plans (m.planned: no animation, no back-face cone) is registered the first time
// it is seen: each strip that is not alpha is put into the vertex cache if it is not there (obj_cache_strip: add_strip's decoding and
// its cache's insert, nothing drawn), and its box and its indices there go into the registry on the card, a group of them for each
// texture, material and vi07 bits. The registry lives as the cache does (emptied with it) and as the model's memory does (its header,
// strip table, tables and packets watched: a model whose memory was written is registered again; the texture's alpha and gloss
// bytes looked at each frame). Each frame, for each model in sight in a view (the game's test of its box, obj_plan, on the workers),
// the game's thread hands the card an object (the matrix the strips' boxes go against) and a job for each of its groups, in a bin of
// the group's texture in that view (one node in that texture's list, where the strips' nodes went); the card tests each strip's box
// as CullVisibleStrips does and writes its draw (native_objects.comp), and the bin is drawn in one call where its node is read.
// What stays the lists': the alpha strips (their order is the depth's), the animated models, a model of its own matrix that moved
// since the frame before (its draws go halfway between frames, mid_resolve), the views but the players', the mirror's and the
// reflections'. HP2_OBJECTS=0: all by the lists, as before.
struct ObjGroup {
    u32 info, material;                     // the texture, the eLightMaterial (UINT32_MAX: the view's default, elGetDefaultLightMaterial)
    u32 flags;                              // the strips' vi07 bits (strip flags | the texture's gloss bit), the model's mask not yet off
    u32 strip0, n;                          // in the registry: its pieces
    u32 min_a;                              // the least alpha of its strips' vertices (CachedStrip::min_a: atest_never)
    u32 cmds;                               // the most draws its pieces can make (NativeObjJob::cmds)
    u32 idx;                                // its pieces' indices
};
struct ObjInfo {
    u32 info;
    s8 alpha, gloss;                        // its bytes +77 and +116 as registered
};
// (stage 8) a car model's memory (ObjModel::spans): a span watched (its pages' generations summed), or one on a page the car's calls
// write, read and summed by its bytes each frame (car_bytes)
struct CarSpan {
    u32 lo, hi;
    bool hashed;
};
struct ObjModel {
    u32 solid;
    u32 lo, hi;                             // the memory it lives in, watched
    u64 sum;                                // memwatch_sum of it when registered
    u32 group0, groups, strips, cmds, idx;  // strips: its pieces; cmds: the most draws they can make; idx: their indices
    u32 info0, infos;                       // its textures (g_obj_infos)
    u32 checked;                            // the frame it was last looked at
    u32 retry;                              // not registered: tried again from this frame (0: only when its memory changes)
    bool ok, alpha;                         // registered; has alpha strips
    // (stage 8, 2026-12-12) a car's model: its groups by the texture's and the material's slot (ObjGroup's info and material; the
    // call's entries are read as it is made, obj_car_emit; ObjInfo's info is the slot), its memory's spans and what they summed to,
    // the header's fields the registry rests on (car_head), its strips that stay the stream's (a side mirror's glass: a bit a strip),
    // how often its memory changed lately, since when it is as it is, and till when it stays the stream's (its memory kept changing)
    bool car;
    std::vector<CarSpan> spans;
    u64 bytes_sum;
    u32 head[10];
    std::vector<u32> keep;
    u32 churn, made, hold;
    u8 car_why;                             // not registered: why (kCarRefused)
};
static std::unordered_map<u32, u32> g_obj_by_solid;
static std::vector<ObjModel> g_obj_models;
static std::vector<ObjGroup> g_obj_groups;
static std::vector<ObjInfo> g_obj_infos;
static u32 g_obj_gen, g_obj_strip_n;        // the cache's generation the registry is of; its pieces so far
struct ObjMoved {
    float now[16], prev[16];
    u32 frame;
    bool seen, has_prev;
};
// by the matrix's address (a model with a rigid animation: its model's above the table's matrix's, its matrix being made each frame):
// an object's place now and the frame before
static std::unordered_map<u64, ObjMoved> g_obj_moved;

// (stage 8, 2026-12-12 02:00) why a car's model is not the card's: the calls by why (NativeObjStats::car_refused, the log's line) and a
// line a model once (obj_model_car). obj_register says why it gave up in g_reg_why (read for the cars' only).
enum { CRF_SHAPE, CRF_CONE, CRF_SLOT, CRF_EMPTY, CRF_GLASS, CRF_NONE, CRF_SPREAD, CRF_FULL, CRF_WATCH, CRF_CACHE, CRF_CHURN, CRF_SCENERY, CRF_COUNT };
extern const char *const kCarRefused[CRF_COUNT] = {
    "no strips or no tables", "a back-face cone (the game's own test)", "a texture slot outside its table", "an empty texture entry",
    "a side mirror's glass", "no opaque strip (all of it the stream's: alpha, glass)", "its packets over 1 MB apart", "the registry full",
    "its memory not watchable (a page watched too often)", "no room in the vertex cache", "its memory kept changing (held)",
    "a model of the scenery's too"};
static u8 g_reg_why, g_car_why;

// (stage 8) a car model's header as the registry rests on it: its flags (the cone), its strips' count, its box, its materials' count and
// its strip table (not +184 and +188, the texture and material tables, which may be the call's)
static void car_head(u32 solid, u32 out[10])
{
    out[0] = LH(solid + 50), out[1] = LH(solid + 52), out[2] = LW(solid + 64), out[3] = LW(solid + 68), out[4] = LW(solid + 72);
    out[5] = LW(solid + 80), out[6] = LW(solid + 84), out[7] = LW(solid + 88), out[8] = LH(solid + 174), out[9] = LW(solid + 176);
}
static u64 car_bytes(u32 lo, u32 hi)
{
    u64 h = 0xcbf29ce484222325ull;
    u32 a = lo;
    for (; a + 8 <= hi; a += 8) {
        u64 w;
        memcpy(&w, host(a), 8);
        h = (h ^ w) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    for (; a < hi; a++) h = (h ^ LB(a)) * 0x100000001b3ull;
    return h;
}
static u64 car_spans_sum(const ObjModel &o)
{
    u64 sum = 0;
    for (const CarSpan &q : o.spans)
        if (q.hashed) sum += car_bytes(q.lo, q.hi), g_frame.obj_stats.car_hashed += q.hi - q.lo;
        else sum += memwatch_sum(q.lo, q.hi - q.lo);
    return sum;
}
// (2026-12-15) stage A of the plan of 2026-12-15 ("давай сразу внедрять поэтапно"): all of a car's on the card. Two of what kept a
// car's model the stream's, each with its switch:
// - a page the memory watch will not have (written too often lately, memwatch's kBusy; a car model's strip table and packets share
//   pages with what the game writes as it draws: the tyres, the side mirrors, the driver, the scuffs, the bodies' copies of a car
//   that can be damaged) is read and summed by its bytes once a frame, as the pages its own calls write (car_spans_sum): the model
//   the card's, and what changes in it (a hit, its scuffs) found the next frame, its changed strips alone new in the vertex cache
//   (strip_key). HP2_CARBUSY=0: such a model the stream's, as before (CRF_WATCH).
// - a model with a back-face cone (its flag 4096: the game's BackfaceCullVisibleStrips): the card draws the strips the game's own
//   table lists (obj_car_emit), its cone's test in it. HP2_CARCONE=0: the stream's, as before (CRF_CONE), and the other cars' calls
//   with some strips in sight by the card's test of each strip's box.
static bool carbusy_on()
{
    static const bool on = [] {
        const char *e = getenv("HP2_CARBUSY");
        const bool v = !(e && atoi(e) == 0);
        fprintf(g_hle_log, "native: stage A (2026-12-15): a car model's memory on pages written too often to watch: %s\n",
                v ? "read by its bytes once a frame, the model the card's (HP2_CARBUSY=0 off)" : "the model the stream's, as before (HP2_CARBUSY=0)");
        return v;
    }();
    return on;
}
static bool carcone_on()
{
    static const bool on = [] {
        const char *e = getenv("HP2_CARCONE");
        const bool v = !(e && atoi(e) == 0);
        fprintf(g_hle_log, "native: stage A (2026-12-15): a car's call with some of its strips in sight: %s\n",
                v ? "the strips the game's own table lists (its back-face cone's test too), a model with a cone the card's (HP2_CARCONE=0 off)"
                  : "the card's test of each strip's box, a model with a back-face cone the stream's, as before (HP2_CARCONE=0)");
        return v;
    }();
    return on;
}
// [lo, hi) into o's spans: each run of pages none of which the car's calls write, watched; each part on such a page, by its bytes; a
// run the watch will not have, page by page (stage A: watched where it will, else by its bytes; HP2_CARBUSY=0: not the card's)
static bool car_spans_add(ObjModel &o, u32 lo, u32 hi, const std::vector<u32> &hot)
{
    const auto is_hot = [&](u32 page) { return std::find(hot.begin(), hot.end(), page) != hot.end(); };
    const auto put = [&](u32 a, u32 b, bool hashed) {
        if (!o.spans.empty() && o.spans.back().hashed == hashed && o.spans.back().hi == a) o.spans.back().hi = b;
        else o.spans.push_back({a, b, hashed});
    };
    for (u32 a = lo; a < hi;) {
        const bool h = is_hot(a >> 12);
        u32 b = a;
        while (b < hi && is_hot(b >> 12) == h) b = std::min(hi, ((b >> 12) + 1) << 12);
        if (h || memwatch_watch_range(a, b - a)) {
            put(a, b, h);
        } else {
            if (!carbusy_on()) return false;
            for (u32 p = a; p < b;) {
                const u32 e = std::min(b, ((p >> 12) + 1) << 12);
                put(p, e, !memwatch_watch_range(p, e - p));
                p = e;
            }
        }
        a = b;
    }
    return true;
}

// a strip in the cache (put there if new): its place there. False: not a strip VU1 draws, or no room for it this frame (room false)
static bool obj_cache_strip(u32 data, u32 qwords, CachedStrip &out, bool &room)
{
    room = true;
    const StripSeen *seen = strip_seen(data);
    if (seen->fast && seen->data == data && seen->qwords == qwords && seen->generation == g_strip_generation &&
        seen->stamp == memwatch_stamp(data, qwords * 16)) {
        out = seen->strip;
        return true;
    }
    const StripKey key = strip_key(data, qwords);
    if (const CachedStrip *hit = strip_find(key)) {
        out = *hit;
        return true;
    }
    NativeVertex tri[84], in[30];
    u8 ix[84];
    u32 n = 0, tri_n = 0;
    if (!strip_unpack(data, qwords, in, ix, tri, n, tri_n)) return false;
    if (!geo_room(n, tri_n)) {
        room = false;
        return false;
    }
    u8 sa = 255;
    for (u32 i = 0; i < n; i++) sa = std::min(sa, in[i].a);
    const u32 base = geo_insert(key, in, n, ix, tri_n, sa);
    if (g_cache_checking) g_strip_check[key].assign(tri, tri + tri_n);
    out = {base, tri_n, (u16)n, sa, 0};
    return true;
}

// ---- stage B of the plan of 2026-12-15 (one pass a material): the seams ------------------------------------------------------------
// The road's shine (VU1's second kick) and a gloss body's sphere map (its third) are drawn by the PS2 over a strip after its base, a
// strip at a time: the base, then the shine twice (Cs Ad + Cd). Where two triangles of ONE strip lie over each other on one plane, each
// adds its share in each of those passes: the reflection four times there, not two - the thin light line on the bodies of 22 of the 44
// cars (offline over data/CARS/*/GEOMETRY.geo, 2026-12-15: 1 to 8 such pairs a car, up to 0.014 m2; none on the F50). Two strips over
// each other do not: the later one's base overwrites the earlier one's. native_vk.cpp's stage B draws a bin of the card's objects in
// one pass (the shine read in the base's pass, its two adds made there), which has the later triangle's base and two adds at such a
// place, as two strips have it. So a strip with such a pair keeps the PS2's passes: kSeamFlag in its group's bits puts it into bins of
// its own (obj_emit, obj_car_emit), drawn as before, and the line stays as the PS2 drew it. HP2_ONEPASS=0: no strip marked, the bins
// as before.
static bool onepass_reg_on()
{
    static const bool on = !(getenv("HP2_ONEPASS") && atoi(getenv("HP2_ONEPASS")) == 0);
    return on;
}
// the area two triangles on one plane have in common: the first cut by the second's edges, in the first's plane (seams.py's)
static double seam_overlap(const double a3[3][3], const double b3[3][3])
{
    const double e1[3] = {a3[1][0] - a3[0][0], a3[1][1] - a3[0][1], a3[1][2] - a3[0][2]};
    const double e2[3] = {a3[2][0] - a3[0][0], a3[2][1] - a3[0][1], a3[2][2] - a3[0][2]};
    double n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    const double ln = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    const double lu = sqrt(e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]);
    if (ln < 1e-12 || lu <= 0.0) return 0.0;
    for (double &x : n) x /= ln;
    const double u[3] = {e1[0] / lu, e1[1] / lu, e1[2] / lu};
    const double v[3] = {n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0]};
    struct P2 {
        double x, y;
    };
    const auto flat = [&](const double *p) {
        const double d[3] = {p[0] - a3[0][0], p[1] - a3[0][1], p[2] - a3[0][2]};
        return P2{d[0] * u[0] + d[1] * u[1] + d[2] * u[2], d[0] * v[0] + d[1] * v[1] + d[2] * v[2]};
    };
    const auto area = [](const P2 *q, int m) {
        double s = 0.0;
        for (int i = 0; i < m; i++) s += q[i].x * q[(i + 1) % m].y - q[(i + 1) % m].x * q[i].y;
        return s / 2;
    };
    P2 a[3] = {flat(a3[0]), flat(a3[1]), flat(a3[2])}, b[3] = {flat(b3[0]), flat(b3[1]), flat(b3[2])};
    if (area(a, 3) < 0) std::swap(a[0], a[2]);
    if (area(b, 3) < 0) std::swap(b[0], b[2]);
    P2 poly[8], next[8];                    // (a triangle cut by three edges: six corners at most)
    int m = 3;
    for (int i = 0; i < 3; i++) poly[i] = a[i];
    for (int e = 0; e < 3; e++) {
        const P2 p0 = b[e], p1 = b[(e + 1) % 3];
        const auto side = [&](const P2 &p) { return (p1.x - p0.x) * (p.y - p0.y) - (p1.y - p0.y) * (p.x - p0.x); };
        int k = 0;
        for (int i = 0; i < m && k < 7; i++) {
            const P2 p = poly[i], q = poly[(i + 1) % m];
            const double sp = side(p), sq = side(q);
            if (sp >= 0) next[k++] = p;
            if ((sp >= 0) != (sq >= 0) && k < 8) {
                const double t = sp / (sp - sq);
                next[k++] = {p.x + t * (q.x - p.x), p.y + t * (q.y - p.y)};
            }
        }
        m = k;
        if (!m) return 0.0;
        for (int i = 0; i < m; i++) poly[i] = next[i];
    }
    return fabs(area(poly, m));
}
// a strip two of whose own triangles lie over each other on one plane (seams.py's test: the normals within 0.81 degrees of each other,
// the one's first corner within 0.1 mm of the other's plane, their boxes meeting, an area in common above 0.01 mm2)
static bool strip_has_seam(u32 data, u32 qwords)
{
    NativeVertex tri[84], in[30];
    u8 ix[84];
    u32 n = 0, tri_n = 0;
    if (!strip_unpack(data, qwords, in, ix, tri, n, tri_n)) return false;
    const u32 count = std::min<u32>(tri_n / 3, 28);
    if (count < 2) return false;
    double P[28][3][3], N[28][3], D[28], lo[28][3], hi[28][3];
    bool ok[28];
    for (u32 t = 0; t < count; t++) {
        for (int c = 0; c < 3; c++) {
            const NativeVertex &x = tri[t * 3 + c];
            P[t][c][0] = x.x, P[t][c][1] = x.y, P[t][c][2] = x.z;
        }
        const double e1[3] = {P[t][1][0] - P[t][0][0], P[t][1][1] - P[t][0][1], P[t][1][2] - P[t][0][2]};
        const double e2[3] = {P[t][2][0] - P[t][0][0], P[t][2][1] - P[t][0][1], P[t][2][2] - P[t][0][2]};
        const double c3[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        const double ar = sqrt(c3[0] * c3[0] + c3[1] * c3[1] + c3[2] * c3[2]);
        ok[t] = ar > 1e-12;
        for (int k = 0; k < 3; k++) {
            N[t][k] = ok[t] ? c3[k] / ar : c3[k];
            lo[t][k] = std::min(P[t][0][k], std::min(P[t][1][k], P[t][2][k])) - 1e-5;
            hi[t][k] = std::max(P[t][0][k], std::max(P[t][1][k], P[t][2][k])) + 1e-5;
        }
        D[t] = N[t][0] * P[t][0][0] + N[t][1] * P[t][0][1] + N[t][2] * P[t][0][2];
    }
    for (u32 i = 0; i < count; i++) {
        if (!ok[i]) continue;
        for (u32 j = i + 1; j < count; j++) {
            if (!ok[j] || fabs(N[i][0] * N[j][0] + N[i][1] * N[j][1] + N[i][2] * N[j][2]) <= 0.9999) continue;
            bool meet = true;
            for (int k = 0; k < 3 && meet; k++) meet = lo[j][k] <= hi[i][k] && hi[j][k] >= lo[i][k];
            if (!meet || fabs(N[j][0] * P[i][0][0] + N[j][1] * P[i][0][1] + N[j][2] * P[i][0][2] - D[j]) >= 1e-4) continue;
            if (seam_overlap(P[i], P[j]) > 1e-8) return true;
        }
    }
    return false;
}

// A model into the registry. 0: registered; 1: not now (no room in the cache this frame, the registry full, its memory not
// watched): tried again later; 2: not one the card can have while its memory is what it is
static int obj_register(ObjModel &o)
{
    const u32 solid = o.solid;
    g_reg_why = CRF_SHAPE;
    if (!solid) return 2;
    const s32 n = (s32)(s16)LH(solid + 52);
    const u32 table = LW(solid + 176), textures = LW(solid + 184), materials = LW(solid + 188);
    const s32 material_n = (s32)(s16)LH(solid + 174);
    const s32 slots = (s32)(s16)LH(solid + 172);    // (eSolid::NumTextureTableEntries)
    const bool car = o.car;
    if (n <= 0 || n > 4096 || !table || !textures) return 2;
    g_reg_why = CRF_CONE;
    if (car && (LH(solid + 50) & 4096) && !carcone_on()) return 2;     // (stage 8) a back-face cone: the game's own test, the stream's
                                                        // (stage A: the card's by the game's table, obj_car_emit)
    g_reg_why = CRF_FULL;
    if (g_obj_strip_n + 2 * (u32)n > kObjStripCap) return 1;      // (its pieces and their strips: at most two records a strip)
    u32 lo = solid, hi = solid + 192;
    // (stage 8) a car's: its strip table and its packets apart (car_spans_add); its tables' entries never (each call's)
    u32 plo = UINT32_MAX, phi = 0, tlo = UINT32_MAX, thi = 0;
    const auto span = [&](u32 a, u32 bytes) {
        lo = std::min(lo, a);
        hi = std::max(hi, a + bytes);
    };
    if (car) {
        lo = table, hi = table + (u32)n * 64;
        o.keep.assign(((u32)n + 31) / 32, 0u);
    } else {
        span(table, (u32)n * 64);
    }
    struct One {
        u32 info, material, flags, data, qwords, min_a;
        NativeObjStrip rec;
        bool bad;
        u32 index;                          // its number in the model (NativeObjStrip::index)
    };
    static std::vector<One> list;
    list.clear();
    const u32 info0 = (u32)g_obj_infos.size();
    const auto note_info = [&](u32 key, u32 info) {     // (key: the texture, or a car's slot)
        for (u32 k = info0; k < g_obj_infos.size(); k++)
            if (g_obj_infos[k].info == key) return;
        g_obj_infos.push_back({key, (s8)LB(info + 77), (s8)LB(info + 116)});
    };
    bool alpha = false;
    for (s32 i = 0; i < n; i++) {
        const u32 strip = table + (u32)i * 64;
        const s32 slot = (s32)(s8)LB(strip);
        const u32 at = textures + ((u32)slot << 3);
        if (car) {
            if (slot < 0 || (slots > 0 && slot >= slots)) {     // (a slot past its table: never read, 2026-12-12 02:00)
                g_obj_infos.resize(info0);
                g_reg_why = CRF_SLOT;
                return 2;
            }
            tlo = std::min(tlo, at), thi = std::max(thi, at + 8);
        } else {
            span(at, 8);
        }
        const u32 info = LW(at + 4);
        const u32 data = LW(strip + 8), qwords = LH(strip + 12), strip_flags = LH(strip + 14);
        if (strip_flags & 1024) continue;   // (never drawn: RenderStrips's)
        if (!info) {
            g_obj_infos.resize(info0);
            g_reg_why = CRF_EMPTY;
            return 2;
        }
        note_info(car ? (u32)slot : info, info);
        if ((s8)LB(info + 77) != 0) {       // alpha: the lists'
            alpha = true;
            continue;
        }
        u32 material = UINT32_MAX;          // (plan_model's: the default where the strip's number is not in the table, else the entry, 0 too)
        if (car) {
            material = (u32)(s32)(s8)LB(strip + 31);    // (stage 8: the slot; the call's table is read as it is made)
        } else if (materials) {
            const s32 index = (s8)LB(strip + 31);
            if (index >= 0 && index < material_n) {
                span(materials + ((u32)index << 3), 8);
                material = LW(materials + ((u32)index << 3) + 4);
            }
        }
        if (car && (!data || !qwords || glass_row(data, qwords) >= 0)) {
            o.keep[(u32)i >> 5] |= 1u << (i & 31);      // (stage 8: a side mirror's glass, the stream's: mirror_glass_now)
            continue;
        }
        if (!data || !qwords || mirror_glass_now(data, qwords)) {
            g_obj_infos.resize(info0);
            g_reg_why = CRF_GLASS;
            return 2;
        }
        if (car) plo = std::min(plo, data), phi = std::max(phi, data + qwords * 16);
        else span(data, qwords * 16);
        One one = {};
        one.info = car ? (u32)slot : info;  // (stage 8: a car's group is its texture's slot, obj_car_emit reads the call's entry by it)
        one.material = material;
        one.flags = strip_flags | ((s8)LB(info + 116) ? 4u : 0u);
        if (onepass_reg_on() && (strip_flags & 0x140u)) {      // (stage B) the road's shine or a sphere map: a seam keeps the passes
            g_frame.obj_stats.shine_strips++;
            if (strip_has_seam(data, qwords)) {
                one.flags |= kSeamFlag;
                g_frame.obj_stats.seam_strips++;
            }
        }
        one.data = data;
        one.qwords = qwords;
        one.index = (u32)i;
        memcpy(one.rec.lo, host(strip + 16), 12);
        memcpy(one.rec.hi, host(strip + 32), 12);
        list.push_back(one);
    }
    if (car) {
        // (stage 8) a page the car's calls write (its header's, whose +184 and +188 may be the call's; its texture table's entries,
        // ApplyReplacementTextureTable's and UpdateLightStateTextures'; its material table's, ReplaceLightMaterial's) is never
        // watched: what of the strip table and the packets lies on one is read and summed by its bytes once a frame (car_spans_sum)
        if (plo >= phi || phi - plo > (1u << 20)) {
            g_obj_infos.resize(info0);
            g_reg_why = plo >= phi ? CRF_NONE : CRF_SPREAD;
            return 2;
        }
        static std::vector<u32> hot;
        hot.clear();
        const auto heat = [&](u32 a0, u32 a1) {
            if (a1 > a0)
                for (u32 q = a0 >> 12; q <= (a1 - 1) >> 12; q++) hot.push_back(q);
        };
        heat(solid, solid + 192);
        heat(tlo, thi);
        if (materials && material_n > 0) heat(materials, materials + (u32)material_n * 8);
        o.spans.clear();
        if (!car_spans_add(o, lo, hi, hot) || !car_spans_add(o, plo, phi, hot)) {
            g_obj_infos.resize(info0);
            g_reg_why = CRF_WATCH;
            return 1;
        }
        o.lo = lo, o.hi = hi;
    } else {
        if (hi - lo > (1u << 20)) {
            g_obj_infos.resize(info0);
            g_reg_why = CRF_SPREAD;
            return 2;
        }
        if (!memwatch_watch_range(lo, hi - lo)) {
            g_obj_infos.resize(info0);
            g_reg_why = CRF_WATCH;
            return 1;
        }
        o.lo = lo, o.hi = hi;
        o.sum = memwatch_sum(lo, hi - lo);
    }
    // the groups: texture, material, bits, as each is first met; a group's strips in the model's order. The strips new to the cache
    // go into it a group after another, so that a group's lie one after another there (a piece, below: one draw for a row of them)
    static std::vector<u32> keys, order;
    keys.clear();
    order.clear();
    for (One &one : list) {
        u32 gid = 0;
        while (gid < keys.size() / 3 && !(keys[gid * 3] == one.info && keys[gid * 3 + 1] == one.material && keys[gid * 3 + 2] == one.flags)) gid++;
        if (gid == keys.size() / 3) keys.push_back(one.info), keys.push_back(one.material), keys.push_back(one.flags);
        one.min_a = gid;                    // (the group's number for now)
    }
    for (u32 gid = 0; gid < keys.size() / 3; gid++)
        for (u32 i = 0; i < (u32)list.size(); i++)
            if (list[i].min_a == gid) order.push_back(i);
    for (const u32 i : order) {
        One &one = list[i];
        CachedStrip cs;
        bool room;
        if (!obj_cache_strip(one.data, one.qwords, cs, room)) {
            if (!room) {
                g_obj_infos.resize(info0);
                g_reg_why = CRF_CACHE;
                return 1;
            }
            one.bad = true;                 // (nothing VU1 draws: the lists drew nothing of it either, g_stat.bad)
            continue;
        }
        one.rec.first = cs.base;
        one.rec.count = cs.count;
        one.min_a = cs.min_a;
        one.rec.index = one.index;
    }
    // A group's pieces (NativeObjStrip): its strips that lie one after another in the cache, up to 32 of them (HP2_OBJPIECE, 1: a
    // strip a piece, as before), as one draw with their boxes' box (the same triangles in the same order). In the registry the
    // group's pieces one after another (its job's), then the strips of its pieces of more than one, for the card's test of a piece
    // partly in sight. A piece's draws at most: 1, or the runs of its strips in sight (half of them, rounded up).
    static const u32 piece_most = [] {
        const char *e = getenv("HP2_OBJPIECE");
        const int v = e ? atoi(e) : 32;
        return (u32)std::clamp(v, 1, 32);
    }();
    struct Piece {
        NativeObjStrip rec;
        u32 s0, sn;                         // its strips in `strips`
    };
    static std::vector<Piece> pieces;
    static std::vector<NativeObjStrip> strips;
    o.group0 = (u32)g_obj_groups.size();
    o.groups = o.strips = o.cmds = o.idx = 0;
    o.alpha = alpha;
    o.info0 = info0;
    o.infos = (u32)g_obj_infos.size() - info0;
    for (size_t at = 0; at < order.size();) {
        const One &head = list[order[at]];
        ObjGroup gr = {head.info, head.material, head.flags, g_obj_strip_n, 0, 255, 0, 0};
        pieces.clear();
        strips.clear();
        for (; at < order.size(); at++) {
            const One &x = list[order[at]];
            if (x.info != gr.info || x.material != gr.material || x.flags != gr.flags) break;
            if (x.bad) continue;
            gr.min_a = std::min(gr.min_a, x.min_a);
            g_frame.obj_stats.reg_strips++;
            if (!pieces.empty()) {
                Piece &pc = pieces.back();
                // (and under 60000 indices: native_objects.comp's index lists keep a run's count in 16 bits)
                if (pc.sn < piece_most && pc.rec.first + pc.rec.count == x.rec.first && pc.rec.count + x.rec.count < 60000) {
                    for (int k = 0; k < 3; k++) pc.rec.lo[k] = std::min(pc.rec.lo[k], x.rec.lo[k]), pc.rec.hi[k] = std::max(pc.rec.hi[k], x.rec.hi[k]);
                    pc.rec.count += x.rec.count;
                    pc.sn++;
                    strips.push_back(x.rec);
                    continue;
                }
            }
            pieces.push_back({x.rec, (u32)strips.size(), 1});
            strips.push_back(x.rec);
        }
        if (pieces.empty()) continue;
        const u32 base = g_obj_strip_n;
        u32 sub = base + (u32)pieces.size();
        for (u32 i = 0; i < (u32)pieces.size(); i++) {
            Piece &pc = pieces[i];
            if (pc.sn > 1) pc.rec.sub0 = sub, pc.rec.subn = pc.sn, sub += pc.sn;
            else pc.rec.sub0 = base + i, pc.rec.subn = 1;
            g_frame.obj_put.push_back(pc.rec);
            g_frame.obj_put_at.push_back(base + i);
            if (car) {                      // (stage 8: its casters' geometry, obj_car_casters)
                if (g_obj_piece_rng.size() < base + i + 1) g_obj_piece_rng.resize(base + i + 1);
                g_obj_piece_rng[base + i] = {pc.rec.first, pc.rec.count};
            }
            gr.cmds += std::max<u32>(1, (pc.sn + 1) / 2);
            gr.idx += pc.rec.count;
        }
        u32 at_sub = base + (u32)pieces.size();
        for (const Piece &pc : pieces) {
            if (pc.sn < 2) continue;
            for (u32 q = 0; q < pc.sn; q++) {
                NativeObjStrip r = strips[pc.s0 + q];
                r.sub0 = at_sub, r.subn = 1;
                g_frame.obj_put.push_back(r);
                g_frame.obj_put_at.push_back(at_sub++);
            }
        }
        g_obj_strip_n = sub;
        gr.n = (u32)pieces.size();
        g_obj_groups.push_back(gr);
        o.groups++;
        o.strips += gr.n;
        o.cmds += gr.cmds;
        o.idx += gr.idx;
    }
    g_frame.obj_stats.reg_pieces += o.strips;
    return 0;
}

// the model's place in the registry (+1), registered now if it is new or its memory was written; 0: the lists' way
// the cache emptied (or a frame's new strips lost): the registry with it
static void obj_registry_fresh()
{
    if (g_obj_gen == g_strip_generation && !g_obj_lost) return;
    g_obj_lost = false;
    if (!g_obj_models.empty()) g_frame.obj_stats.resets++;
    g_obj_by_solid.clear();
    g_obj_models.clear();
    g_obj_groups.clear();
    g_obj_infos.clear();
    g_obj_piece_rng.clear();
    g_obj_strip_n = 0;
    g_obj_gen = g_strip_generation;
}
static u32 obj_model(u32 model)
{
    const u32 solid = LW(model + 12);
    obj_registry_fresh();
    u32 at = UINT32_MAX;
    if (const auto it = g_obj_by_solid.find(solid); it != g_obj_by_solid.end()) {
        at = it->second;
        ObjModel &o = g_obj_models[at];
        if (o.car) return 0;                // (stage 8: a car's model; never both)
        if (o.checked == g_frame_no) return o.ok ? at + 1 : 0;
        bool same = memwatch_sum(o.lo, o.hi - o.lo) == o.sum;
        for (u32 k = 0; k < o.infos && same; k++) {
            const ObjInfo &f = g_obj_infos[o.info0 + k];
            same = (s8)LB(f.info + 77) == f.alpha && (s8)LB(f.info + 116) == f.gloss;
        }
        if (same && (o.ok || !o.retry || o.retry > g_frame_no)) {
            o.checked = g_frame_no;
            return o.ok ? at + 1 : 0;
        }
    }
    ObjModel o = {};
    o.solid = solid;
    o.checked = g_frame_no;
    o.lo = solid, o.hi = solid + 4;
    const int why = obj_register(o);
    o.ok = why == 0;
    if (why == 1) o.retry = g_frame_no + 30;    // (the cache is emptied for room at a frame's end: soon)
    if (why == 0) g_frame.obj_stats.registered++;
    else g_frame.obj_stats.reg_failed++;
    if (why != 0 && !o.sum) o.sum = memwatch_sum(o.lo, o.hi - o.lo);
    if (at == UINT32_MAX) {
        at = (u32)g_obj_models.size();
        g_obj_models.push_back(o);
        g_obj_by_solid.emplace(solid, at);
    } else {
        g_obj_models[at] = o;
    }
    return o.ok ? at + 1 : 0;
}

// (stage 8) a car's model in the registry (+1; 0: the stream's), registered now if it is new or its memory changed: checked once a frame
// (its header's fields, its spans), its textures each call (obj_car_emit)
static u32 obj_model_car(u32 solid)
{
    obj_registry_fresh();
    u32 head[10];
    car_head(solid, head);
    u32 at = UINT32_MAX, churn = 0;
    if (const auto it = g_obj_by_solid.find(solid); it != g_obj_by_solid.end()) {
        at = it->second;
        ObjModel &o = g_obj_models[at];
        if (!o.car) {                       // (a model of the scenery's: never both)
            g_car_why = CRF_SCENERY;
            return 0;
        }
        if (o.checked == g_frame_no || o.hold > g_frame_no) {
            g_car_why = o.hold > g_frame_no ? (u8)CRF_CHURN : o.car_why;
            return o.ok && o.checked == g_frame_no ? at + 1 : 0;
        }
        o.checked = g_frame_no;
        const bool same = !memcmp(head, o.head, sizeof head) && car_spans_sum(o) == o.bytes_sum;
        if (same && (o.ok || !o.retry || o.retry > g_frame_no)) {
            g_car_why = o.car_why;
            return o.ok ? at + 1 : 0;
        }
        churn = (o.made + 600 < g_frame_no ? 0u : o.churn) + (o.ok && !same ? 1u : 0u);
        if (churn >= 8) {                   // its memory written again and again: the stream's for half a minute
            o.ok = false;
            o.hold = o.retry = g_frame_no + 1800;
            o.churn = 0;
            memcpy(o.head, head, sizeof head);
            o.bytes_sum = car_spans_sum(o);
            g_frame.obj_stats.car_churn++;
            g_car_why = CRF_CHURN;
            return 0;
        }
    }
    ObjModel o = {};
    o.solid = solid;
    o.car = true;
    o.checked = g_frame_no;
    o.made = g_frame_no;
    o.churn = churn;
    memcpy(o.head, head, sizeof head);
    o.lo = solid, o.hi = solid + 4;
    const int why = obj_register(o);
    o.ok = why == 0;
    if (why == 1) o.retry = g_frame_no + 30;    // (the cache is emptied for room at a frame's end: soon)
    if (why == 0) g_frame.obj_stats.registered++;
    else g_frame.obj_stats.reg_failed++;
    o.car_why = why == 0 ? 0 : g_reg_why < CRF_COUNT ? g_reg_why : (u8)CRF_SHAPE;
    g_car_why = o.car_why;
    if (why != 0) {                         // (said once a model and why: its name, eSolid::Name)
        static std::unordered_set<std::string> told;
        char name[25] = {};
        for (int k = 0; k < 24; k++) {
            const char ch = (char)LB(solid + 16 + (u32)k);
            if (!ch) break;
            name[k] = ch >= 32 && ch < 127 ? ch : '?';
        }
        if (told.size() < 200 && told.insert(std::string(name) + "|" + kCarRefused[o.car_why]).second)
            fprintf(g_hle_log, "native: stage 8, a car's model the card has not: %s (%d strips), %s\n", name[0] ? name : "(no name)",
                    (int)(s16)LH(solid + 52), kCarRefused[o.car_why]);
    }
    o.bytes_sum = car_spans_sum(o);
    if (at == UINT32_MAX) {
        at = (u32)g_obj_models.size();
        g_obj_models.push_back(std::move(o));
        g_obj_by_solid.emplace(solid, at);
    } else {
        g_obj_models[at] = std::move(o);
    }
    return g_obj_models[at].ok ? at + 1 : 0;
}

// an object of its own matrix that moved since the frame before (its place compared, as mid_resolve compares a draw's); mid: then its
// matrix halfway between (as mid_resolve's draws have it, here before the camera: native.vert's mid 3)
static bool obj_moved(u64 key, u32 matrix, float *mid = nullptr)
{
    if (g_obj_moved.size() > (1u << 16)) g_obj_moved.clear();
    ObjMoved &e = g_obj_moved[key];
    if (!e.seen || e.frame != g_frame_no) {
        const bool had = e.seen && e.frame + 1 == g_frame_no;
        memcpy(e.prev, e.now, sizeof e.prev);
        e.has_prev = had;
        read_quads(matrix, e.now, 4);
        e.frame = g_frame_no;
        e.seen = true;
    }
    const bool moved = e.has_prev && memcmp(e.prev, e.now, sizeof e.now) != 0;
    if (moved && mid)
        for (int k = 0; k < 16; k++) mid[k] = 0.5f * (e.prev[k] + e.now[k]);
    return moved;
}

// step 1 of the loop: is the model an object of the card's this frame
static void obj_pick(ScModel &m)
{
    const u32 at = obj_model(m.model);
    if (!at) return;
    const ObjModel &o = g_obj_models[at - 1];
    if (m.anim_local) {                     // (stage 4's end: a rigid animation's matrix, made this frame; by the model and the table's)
        m.moves = obj_moved((u64)m.model << 32 | m.matrix, m.anim_local, m.mid);
    } else if (m.matrix && obj_moved(m.matrix, m.matrix, objanim_on() ? m.mid : nullptr)) {
        if (!objanim_on()) {
            g_frame.obj_stats.moved++;
            return;
        }
        m.moves = true;
    }
    const s32 strips = (s32)(s16)LH(o.solid + 52);
    const u32 cone_words = m.cone && strips > 0 ? (u32)(strips + 31) / 32 : 0;
    if (g_obj_proj_insts + 1 > kObjInstCap || g_obj_proj_jobs + o.groups > kObjJobCap || g_obj_proj_strips + o.cmds > kObjCmdCap ||
        g_obj_proj_idx + o.idx > kObjIdxCap || g_obj_proj_cone + cone_words > kObjConeCap) {
        m.moves = false;
        return;
    }
    g_obj_proj_insts++, g_obj_proj_jobs += o.groups, g_obj_proj_strips += o.cmds, g_obj_proj_idx += o.idx, g_obj_proj_cone += cone_words;
    if (m.moves) g_frame.obj_stats.moved_card++;
    m.obj = at;
    m.alpha_only = o.alpha;
}

// step 2, on the workers: the game's test of the model's box (DetermineVisibleStrips's first half, as plan_model has it) and the
// matrix the card tests its strips' boxes against; its alpha strips planned for the lists
static void obj_plan(ScModel &m, const PlanEnv &env, int slot)
{
    const u32 solid = LW(m.model + 12);
    const u32 matrix = sc_local(m);
    hot_mul_matrix(m.screen, matrix, LW(env.view + 80));       // CalculateLocalToScreenClip
    if (m.flags & 4) {
        m.obj_class = 2;                    // SetAllStripsVisible (with a cone: BackfaceCullVisibleStrips(.., 2), cone_bits below)
    } else {
        float lo[3], hi[3];
        memcpy(lo, host(solid + 64), 12);
        memcpy(hi, host(solid + 80), 12);
        u32 klass = hot_classify_aabb_host(lo, hi, m.screen);
        if (klass == 1) {
            float clip[16];
            hot_mul_matrix(clip, matrix, LW(env.view + 72));    // CalculateLocalToClip
            klass = hot_classify_aabb_host(lo, hi, clip);
        }
        m.obj_class = (u8)klass;
    }
    m.items = 0;
    m.slot = (u16)slot;
    // (stage 4's end) a model with a back-face cone: which of its strips the game's BackfaceCullVisibleStrips keeps by the cone (drawn
    // all, mode 2: the cone read unsigned; across the edge: signed, the card's box test the rest; in sight whole: no cone test)
    m.cone_n = 0;
    if (m.cone && m.obj_class && ((m.flags & 4) || m.obj_class == 1)) cone_bits(m, solid, g_plan[slot].cone, (m.flags & 4) != 0);
    if (m.alpha_only) plan_model(m, env, slot);
}

// a bin: the texture's in the view, of the kind (its passes' bits); made with its node in the texture's list the first time
static u32 obj_bin(Ctx &c, u32 info, u32 target_id, u32 kind, u32 gp)
{
    const u64 key = (u64)info << 32 | (u64)target_id << 16 | kind;
    if (const auto it = g_obj_bin_of.find(key); it != g_obj_bin_of.end()) return it->second;
    u32 active = LW(info + 152);
    if (!active) {                          // (as replay_model: eCreateActiveTexture)
        g_rs_made++;
        rs_arg(c, 4, info);
        c.r[31].d[0] = 0x10df6c;
        F_00104df0(c);
        active = c.r[2].w[0];
    }
    u32 b = UINT32_MAX;
    if (active) {
        const u32 at = (u32)g_frame.obj_bins.size();
        if (rs_add_obj(gp, active + (target_id << 5) + 16, at)) {
            g_frame.obj_bins.emplace_back();
            b = at;
        }
    }
    g_obj_bin_of.emplace(key, b);
    return b;
}

// step 3, in the table's order: the object and its jobs (local, light: what replay_model would put into the lists for it)
// an object's alpha strips in sight (its plan's items, plan_model's) into the port's queue with the game's own depth of each (stage 6:
// "the world's transparent strips sorted by the port", by HOOK_AttachDmaDataListMain)
void F_0010cbf8(Ctx &c);                    // GetAABBZDepth(out, min, max, local world, view)
static void obj_alpha_queue(Ctx &c, const ScModel &m, u32 local_world, u32 light_context, u32 target_id, u32 view_matrix, u32 sp)
{
    const PlanItem *items = g_plan[m.slot].items.data() + m.item0;
    for (u32 i = 0; i < m.items; i++) {
        const PlanItem &it = items[i];
        if (it.kind != PLAN_ALPHA) continue;
        rs_arg(c, 4, sp);
        rs_arg(c, 5, it.strip + 16);
        rs_arg(c, 6, it.strip + 32);
        rs_arg(c, 7, local_world);
        rs_arg(c, 8, view_matrix);
        c.r[31].d[0] = 0x10dfa4;
        F_0010cbf8(c);
        AlphaEntry e;
        e.seq = g_alpha_seq++;
        e.target = target_id;
        e.order = alpha_order(it.info);
        e.z = alpha_zkey(LW(sp));
        e.info = it.info, e.material = it.material, e.parameter = it.parameter, e.data = it.data, e.qwords = it.qwords;
        e.local = local_world, e.light = light_context;
        g_alpha_q.push_back(e);
        g_frame.obj_stats.alpha_port++;
    }
}

static void obj_emit(Ctx &c, const ScModel &m, u32 local, u32 light, u32 target_id, const PlanEnv &env, u32 gp)
{
    if (!m.obj_class) return;
    const ObjModel &o = g_obj_models[m.obj - 1];
    const u32 inst = (u32)g_frame.obj_insts.size();
    u32 mask = env.culling_off ? 256 : 0;
    if (!m.lit) mask |= 448;
    bool any = false;
    for (u32 g = 0; g < o.groups; g++) {
        const ObjGroup gr = g_obj_groups[o.group0 + g];
        if (!gr.n) continue;
        const u32 flags = gr.flags & ~mask;
        const u32 b = obj_bin(c, gr.info, target_id, (flags & 0x144u) | (flags & kSeamFlag ? 0x4000u : 0u), gp);     // (stage B: a seam's apart)
        if (b == UINT32_MAX) continue;
        if (!any) {
            NativeObjInst in;
            memcpy(in.screen, m.screen, sizeof in.screen);
            in.all = m.obj_class == 2 ? 1u : 0u;
            in.cone = 0;
            if (m.cone_n) {                 // (its bits, from its plan's slot)
                in.cone = 1u + (u32)g_frame.obj_cone.size();
                const u32 *bits = g_plan[m.slot].cone.data() + m.cone0;
                g_frame.obj_cone.insert(g_frame.obj_cone.end(), bits, bits + m.cone_n);
                g_frame.obj_stats.cone_models++;
            }
            // how far its box's middle is ahead (W of the screen matrix: the opaque objects near to far, stage 7), and how big it is
            // for that (its box's half diagonal, times the matrix's largest axis, over that: the occluders, native_vk.cpp)
            const u32 solid = LW(m.model + 12);
            float lo[3], hi[3];
            memcpy(lo, host(solid + 64), 12);
            memcpy(hi, host(solid + 80), 12);
            const float cx = 0.5f * (lo[0] + hi[0]), cy = 0.5f * (lo[1] + hi[1]), cz = 0.5f * (lo[2] + hi[2]);
            in.dist = cx * m.screen[3] + cy * m.screen[7] + cz * m.screen[11] + m.screen[15];
            in.target = target_id;
            g_frame.obj_insts.push_back(in);
            NativeMat lm;
            read_quads(local, lm.m, 4);
            g_frame.locals.push_back(lm);
            float axis = 0.0f;
            for (int r = 0; r < 3; r++) axis = std::max(axis, lm.m[r * 4] * lm.m[r * 4] + lm.m[r * 4 + 1] * lm.m[r * 4 + 1] + lm.m[r * 4 + 2] * lm.m[r * 4 + 2]);
            const float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
            const float radius = 0.5f * sqrtf((dx * dx + dy * dy + dz * dz) * axis);
            g_frame.obj_size.push_back(in.dist > 0.0f && std::isfinite(radius) ? radius / in.dist : 0.0f);
            if (m.moves) {
                NativeMat mm;
                memcpy(mm.m, m.mid, sizeof mm.m);
                g_frame.locals.push_back(mm);
            }
            any = true;
        }
        NativeObjJob job;
        job.inst = inst;
        job.strip0 = gr.strip0;
        job.n = gr.n;
        job.bin = b;
        job.ctx = light;
        job.mat = gr.material == UINT32_MAX ? env.default_material : gr.material;
        job.light = -1;
        job.flags = flags;
        job.local = (u32)g_frame.locals.size() - (m.moves ? 1u : 0u);
        job.local_mid = m.moves ? (u32)g_frame.locals.size() : 0u;
        job.next = UINT32_MAX;
        job.min_a = gr.min_a;
        job.cmds = gr.cmds;
        job.idx = gr.idx;
        const u32 j = (u32)g_frame.obj_jobs.size();
        g_frame.obj_jobs.push_back(job);
        NativeObjBin &bin = g_frame.obj_bins[b];
        if (bin.last == UINT32_MAX) bin.first = j;
        else g_frame.obj_jobs[bin.last].next = j;
        bin.last = j;
        bin.jobs++;
        bin.strips += gr.n;
        bin.cmds += gr.cmds;
        bin.idx += gr.idx;
    }
    if (any) g_frame.obj_stats.models_card++;
}

// ---- stage 8 (2026-12-12): a car's RenderStrips call, its opaque strips the card's -------------------------------------------------
// The user's plan of 15:33, its eighth stage: the cars as objects on the card, as the world's models are since stages 3 and 4. A car's
// model is registered once (obj_model_car: by its texture's and material's slots, its strips' boxes and their places in the vertex
// cache) and each RenderStrips call of eModel::Render on it hands the card an object (the call's matrix against the view's) and a job
// for each of its groups, the slot's texture and material as this call has them (a car's own paint, its lamps' state: written into
// the model's tables as the car is drawn, ApplyReplacementTextureTable, UpdateLightStateTextures, ReplaceLightMaterial), in a bin of
// the texture in the view of the cars' own (a car's draw: Ambient Occlusion's world goes before it; the shadows' casters,
// obj_car_casters). Which of its strips are in sight is the game's own answer where that is all or none (DetermineVisibleStrips's
// table), else the card's test of each strip's box (CullVisibleStrips's). With pictures between frames the object goes as the car
// does (its matrix halfway, native.vert's mid 3); a part that turns on the car (a wheel) stays the stream's then.
// 0: the card's; else why not (2 the registry, 3 a texture, 4 a turning part, 5 no room: NativeObjStats::car_stream[why - 1])
static int obj_car_emit(Ctx &c, u32 solid, u32 local_world, u32 light_context, u32 mask, u32 target_id, u32 cur_view, u32 default_material,
                        u32 gp, const u32 **keep)
{
    static bool told;
    if (!told) {
        told = true;
        fprintf(g_hle_log, "native: stage 8, the cars as objects on the card (2026-12-12): on (HP2_OBJCARS=0 off)\n");
    }
    const u32 at = obj_model_car(solid);
    if (!at) {
        g_frame.obj_stats.car_refused[g_car_why < CRF_COUNT ? g_car_why : 0]++;
        return 2;
    }
    const ObjModel &o = g_obj_models[at - 1];
    const u32 textures = LW(solid + 184), materials = LW(solid + 188);
    const s32 material_n = (s32)(s16)LH(solid + 174);
    if (!textures) return 3;
    for (u32 k = 0; k < o.infos; k++) {     // this call's textures: alpha and gloss as registered
        const ObjInfo &f = g_obj_infos[o.info0 + k];
        const u32 info = LW(textures + (f.info << 3) + 4);
        if (!info || (s8)LB(info + 77) != f.alpha || (s8)LB(info + 116) != f.gloss) return 3;
    }
    float L[16], mid[16];
    read_quads(local_world, L, 4);
    bool moves = false;
    NativeSpin spin;
    bool spins = false;                     // (stage A build 2) a part turning on the car: the card's, turned back for each picture
    if (g_double_now && g_car_call.from && g_car_call.moves) {
        const int turn = car_part_spin(solid, L, spin);
        if (turn == 2) return 4;
        spins = turn == 1;
        float before[16];
        mul(before, g_car_call.move, L);    // (mid_matrix's: the part as one body with the car)
        for (int k = 0; k < 16; k++) mid[k] = 0.5f * (before[k] + L[k]);
        moves = true;
    }
    const s32 n = (s32)(s16)LH(solid + 52);
    const u32 cone_words = carcone_on() && n > 0 ? (u32)(n + 31) / 32 : 0;      // (stage A: the table's strips, a bit each)
    if (g_obj_proj_insts + 1 > kObjInstCap || g_obj_proj_jobs + o.groups > kObjJobCap || g_obj_proj_strips + o.cmds > kObjCmdCap ||
        g_obj_proj_idx + o.idx > kObjIdxCap || g_obj_proj_cone + cone_words > kObjConeCap)
        return 5;
    *keep = o.keep.empty() ? nullptr : o.keep.data();
    // the game's answer (DetermineVisibleStrips's table, as RenderStrips is about to read it): none, all, or some (the card's test)
    const u32 table = 0x2d0c80, first = LW(table);
    if (!first || !o.groups) return 0;
    const bool all = first == LW(solid + 176) && LH(table + 4) == 2 && (s32)LH(table + 6) == n && !LW(table + 8);
    g_obj_proj_insts++, g_obj_proj_jobs += o.groups, g_obj_proj_strips += o.cmds, g_obj_proj_idx += o.idx;
    NativeObjInst in;
    hot_mul_matrix(in.screen, local_world, LW(cur_view + 80));     // CalculateLocalToScreenClip: the strips' boxes go against it
    in.all = all ? 1u : 0u;
    in.cone = 0;
    if (!all && cone_words) {
        // (2026-12-15, stage A) some of it: the strips the table lists (its runs: a strip, its class, how many; RenderStrips's walk),
        // a bit a strip of the model, and no others: the game's own answer, its back-face cone's test too (BackfaceCullVisibleStrips's
        // runs). The object then wholly the table's (native_objects.comp: all, and the cone's bits). HP2_CARCONE=0: the card's test of
        // each strip's box, as before
        const u32 t0 = LW(solid + 176);
        const size_t at0 = g_frame.obj_cone.size();
        g_frame.obj_cone.resize(at0 + cone_words, 0u);
        u32 *bits = g_frame.obj_cone.data() + at0;
        u32 e = table;
        for (s32 k = 0; k <= n && LW(e); k++, e += 8) {
            const u32 s0 = LW(e), cnt = LH(e + 6);
            if (s0 < t0 || ((s0 - t0) & 63)) continue;
            const u32 i0 = (s0 - t0) >> 6;
            for (u32 i = i0; i < i0 + cnt && i < (u32)n; i++) bits[i >> 5] |= 1u << (i & 31);
        }
        in.cone = 1u + (u32)at0;
        in.all = 1u;
        g_obj_proj_cone += cone_words;
        g_frame.obj_stats.car_table++;
        if (LH(solid + 50) & 4096) g_frame.obj_stats.car_cone++;
    }
    float lo[3], hi[3];
    memcpy(lo, host(solid + 64), 12);
    memcpy(hi, host(solid + 80), 12);
    const float cx = 0.5f * (lo[0] + hi[0]), cy = 0.5f * (lo[1] + hi[1]), cz = 0.5f * (lo[2] + hi[2]);
    in.dist = cx * in.screen[3] + cy * in.screen[7] + cz * in.screen[11] + in.screen[15];
    in.target = target_id;
    const u32 inst = (u32)g_frame.obj_insts.size();
    bool any = false;
    u32 jobs = 0, spin_at = 0;
    for (u32 g = 0; g < o.groups; g++) {
        const ObjGroup gr = g_obj_groups[o.group0 + g];
        if (!gr.n) continue;
        const u32 flags = gr.flags & ~mask;
        const u32 info = LW(textures + (gr.info << 3) + 4);
        const s32 index = (s32)gr.material;
        const u32 material = materials && index >= 0 && index < material_n ? LW(materials + ((u32)index << 3) + 4) : default_material;
        // (0x8000: the cars' bins, apart from the world's; stage B: 0x4000, a seam's strips apart)
        const u32 b = obj_bin(c, info, target_id, (flags & 0x144u) | 0x8000u | (flags & kSeamFlag ? 0x4000u : 0u), gp);
        if (b == UINT32_MAX) continue;
        if (!any) {
            g_frame.obj_insts.push_back(in);
            NativeMat lm;
            memcpy(lm.m, L, sizeof lm.m);
            g_frame.locals.push_back(lm);
            float axis = 0.0f;
            for (int r = 0; r < 3; r++) axis = std::max(axis, L[r * 4] * L[r * 4] + L[r * 4 + 1] * L[r * 4 + 1] + L[r * 4 + 2] * L[r * 4 + 2]);
            const float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
            const float radius = 0.5f * sqrtf((dx * dx + dy * dy + dz * dz) * axis);
            g_frame.obj_size.push_back(in.dist > 0.0f && std::isfinite(radius) ? radius / in.dist : 0.0f);
            if (moves) {
                NativeMat mm;
                memcpy(mm.m, mid, sizeof mm.m);
                g_frame.locals.push_back(mm);
            }
            if (spins) {
                g_frame.obj_spins.push_back(spin);
                spin_at = (u32)g_frame.obj_spins.size();
                g_frame.obj_stats.car_spin++;
            }
            any = true;
        }
        NativeObjJob job;
        job.inst = inst;
        job.strip0 = gr.strip0;
        job.n = gr.n;
        job.bin = b;
        job.ctx = light_context;
        job.mat = material;
        job.light = -1;
        job.flags = flags;
        job.local = (u32)g_frame.locals.size() - (moves ? 1u : 0u);
        job.local_mid = moves ? (u32)g_frame.locals.size() : 0u;
        job.next = UINT32_MAX;
        job.min_a = gr.min_a;
        job.cmds = gr.cmds;
        job.idx = gr.idx;
        job.spin_at = spin_at;
        const u32 j = (u32)g_frame.obj_jobs.size();
        g_frame.obj_jobs.push_back(job);
        if (g_car_job_from.size() < j + 1) g_car_job_from.resize(j + 1, 0u);
        g_car_job_from[j] = g_car_call.from;
        NativeObjBin &bin = g_frame.obj_bins[b];
        if (bin.last == UINT32_MAX) bin.first = j;
        else g_frame.obj_jobs[bin.last].next = j;
        bin.last = j;
        bin.jobs++;
        bin.strips += gr.n;
        bin.cmds += gr.cmds;
        bin.idx += gr.idx;
        jobs++;
    }
    if (any) g_frame.obj_stats.car_calls++, g_frame.obj_stats.car_jobs += jobs;
    return 0;
}

static void stuff_scenery_native(Ctx &c)
{
    const u32 self = c.r[4].w[0], view = c.r[5].w[0], gp = c.r[28].w[0], sp0 = c.r[29].w[0];
    const u64 ra = c.r[31].d[0];
    g_sc_calls++;
    // the view's part of the table: the cull info whose view this is, the first of them
    u32 from = 0, to = 0;
    const s32 infos = (s32)LW(self + 2080);
    for (s32 i = 0; i < infos; i++) {
        const u32 info = self + (u32)i * 208;
        if (LW(info + 128) != view) continue;
        from = LW(info + 136);
        to = LW(info + 140);
        break;
    }
    if (from >= to) return;
    rs_arg(c, 29, sp0 - 160);               // the game's frame: what is called stands under it
    c.r[31].d[0] = 0x10de08;
    F_00105838(c);                          // eGetCurrentRenderTarget
    const u32 target = c.r[2].w[0], target_id = LW(target);
    c.r[31].d[0] = 0x10de48;
    F_00107ca8(c);                          // eGetCurrentView
    const u32 cur_view = c.r[2].w[0], view_matrix = LW(cur_view + 68);
    c.r[31].d[0] = 0x10de54;
    F_00116a68(c);                          // elGetDefaultLightMaterial
    PlanEnv env;
    env.view = view;
    env.culling_off = !LW(gp - 25040);
    env.opaque_off = LW(target + 84);
    env.default_material = c.r[2].w[0];
    const u32 world_light = LW(view + 112), eye = LW(view + 56);
    // 1. the table (and which models are the card's objects: the players' views, the mirror's, the reflections')
    g_sc.clear();
    const bool objects = g_obj_frame && (target_id == 1 || target_id == 2 || (target_id >= 7 && target_id <= 13));
    const bool anim = objects && objanim_on();      // (stage 4's end: where the card's objects are)
    for (u32 e = from; e < to; e += 8) {
        const u32 word = LW(e);
        ScModel m = {};
        m.model = word & ~3u;
        m.matrix = LW(e + 4);
        m.flags = (word & 3) == 2 ? 4 : 0;
        const u32 solid = LW(m.model + 12);
        m.lit = !m.matrix ? world_light != 0 : solid && (LH(solid + 50) & 0x1c0);
        if (anim && solid && !LW(m.model + 16)) {
            // (stage 4's end) eModel::Render's start, as the game's: the rigid animation with the entry's model, then the vertex one,
            // then the test with the model the vertex animation left (BackfaceCullVisibleStrips's numbers for one with a cone)
            if (LW(solid + 168) && LH(m.model + 22)) {
                const u32 in = m.matrix ? m.matrix : 0x2dc380u;
                rs_arg(c, 4, m.model);
                rs_arg(c, 5, in);
                c.r[31].d[0] = 0x10dcd0;
                F_0010dbd0(c);              // SetupRigidAnimation
                const u32 out = c.r[2].w[0];
                if (out != in) m.anim_local = out, g_frame.obj_stats.anim_rigid++;
            }
            if (LW(LW(m.model + 12) + 44)) {
                rs_arg(c, 4, m.model);
                c.r[31].d[0] = 0x10dcec;
                F_0010db70(c);              // SetupVertexAnimation
                g_frame.obj_stats.anim_vertex++;
            }
            const u32 now = LW(m.model + 12);
            if (now && (LH(now + 50) & 4096)) {
                // fInvertMatrix of the strips' matrix, the view's way back (w 0) through it: the way in the model's space
                const u32 inv = sp0 - 160 - 256, way = inv + 64;
                rs_arg(c, 29, sp0 - 160 - 256 - 64);
                rs_arg(c, 4, inv);
                rs_arg(c, 5, sc_local(m));
                c.r[31].d[0] = 0x10d0bc;
                F_00126220(c);
                SW(way, LW(cur_view + 32) ^ 0x80000000u);
                SW(way + 4, LW(cur_view + 36) ^ 0x80000000u);
                SW(way + 8, LW(cur_view + 40) ^ 0x80000000u);
                SW(way + 12, 0);
                rs_arg(c, 4, way);
                rs_arg(c, 5, inv);
                rs_arg(c, 6, way);
                c.r[31].d[0] = 0x10d0f4;
                F_0011b2c0(c);
                rs_arg(c, 29, sp0 - 160);
                for (int k = 0; k < 3; k++) {
                    const u32 bits = LW(way + (u32)k * 4);
                    memcpy(&m.cone_d[k], &bits, 4);
                }
                float fov;
                const u32 fb = LW(cur_view + 24);
                memcpy(&fov, &fb, 4);
                m.cone_lim0 = ee_sub(90.0f, ee_mul(fov, 0.5f));
                m.cone = true;
            }
            m.planned = now != 0;
        } else {
            m.planned = solid && !(LW(solid + 168) && LH(m.model + 22)) && !LW(solid + 44) && !(LH(solid + 50) & 4096) && !LW(m.model + 16);
            if (anim && solid && LW(m.model + 16)) g_frame.obj_stats.replaced++;
        }
        if (objects && m.planned) obj_pick(m);
        g_sc.push_back(m);
    }
    // 2. the plans
    const size_t n = g_sc.size(), slots = (size_t)cores_workers() + 1;
    if (g_plan.size() < slots) g_plan.resize(slots);
    for (PlanSlot &ps : g_plan) ps.items.clear(), ps.ranges.clear(), ps.strips.clear(), ps.vis.clear(), ps.cone.clear();
    if (g_strip_seen.empty()) strip_seen(0);        // the table made here, not by two workers at once
    if (n >= 48 && cores_workers()) {
        const size_t piece = 24;
        jobs_each((int)((n + piece - 1) / piece), [&](int at, int slot) {
            for (size_t k = (size_t)at * piece, end = std::min(n, k + piece); k < end; k++)
                if (g_sc[k].obj) obj_plan(g_sc[k], env, slot);
                else if (g_sc[k].planned) plan_model(g_sc[k], env, slot);
        });
    } else {
        for (ScModel &m : g_sc)
            if (m.obj) obj_plan(m, env, 0);
            else if (m.planned) plan_model(m, env, 0);
    }
    // The textures the plans name that nothing has asked for lately (a race's first frame: every texture of the track at once,
    // decoded one after another as the lists were read, 50 ms for 179 of them): decoded by the workers now (native_tex.cpp)
    {
        static std::vector<uint32_t> fresh;
        fresh.clear();
        const auto want = [&](u32 info) {
            if (native_texture_recent(info, g_frame_no) || fresh.size() >= 1024) return;
            bool had = false;
            for (size_t k = fresh.size(); k-- > 0 && !had;) had = fresh[k] == info;
            if (!had) fresh.push_back(info);
        };
        for (const ScModel &m : g_sc) {
            if (!m.planned) continue;
            const PlanItem *items = g_plan[m.slot].items.data() + m.item0;
            for (u32 i = 0; i < m.items; i++) want(items[i].info);
            if (m.obj && m.obj_class) {     // (an object's textures: its groups')
                const ObjModel &o = g_obj_models[m.obj - 1];
                for (u32 g = 0; g < o.groups; g++) want(g_obj_groups[o.group0 + g].info);
            }
        }
        if (fresh.size() >= 8) native_textures_ahead(fresh.data(), fresh.size(), g_frame_no);
    }
    // 3. the table's order: the light context of a lit model with a matrix of its own, then the model
    for (const ScModel &m : g_sc) {
        u32 local = m.matrix, light = 0;
        if (!m.matrix) {
            local = 0x2dc380;
            light = world_light;
        } else if (m.lit) {
            const u32 pos = LW(gp - 19388), end = LW(gp - 19384), next = pos + 288;
            if (!((u64)(s64)(s32)next < (u64)(s64)(s32)end)) {      // FRAME_MALLOC's failure: the model is left out
                SW(gp - 19372, 1);
                SW(gp - 19368, LW(gp - 19368) + 288);
                continue;
            }
            SW(gp - 19388, next);
            if (!pos) continue;
            rs_arg(c, 4, pos);
            rs_arg(c, 5, m.matrix);
            rs_arg(c, 6, 0x2d70f0);
            rs_arg(c, 7, eye + 64);
            rs_arg(c, 8, view);
            c.r[31].d[0] = 0x150fcc;
            F_00115978(c);
            light = pos;
        }
        if (m.anim_local) local = m.anim_local;     // (the rigid animation's matrix: the light stays the table's, as the game's)
        g_sc_models++;
        if (m.obj) {                        // the card's object: its alpha strips into the lists as before, the rest its jobs
            g_sc_planned++;
            rs_arg(c, 29, sp0 - 160 - 80 - 256);
            if (m.items && obj_alpha_on()) {
                obj_alpha_queue(c, m, local, light, target_id, view_matrix, sp0 - 160 - 80 - 256);
            } else if (m.items) {
                replay_model(c, m, local, light, target_id, view_matrix, sp0 - 160 - 80 - 256);
                g_frame.obj_stats.alpha_lists += m.items;
            }
            obj_emit(c, m, local, light, target_id, env, gp);
            rs_arg(c, 29, sp0 - 160);
        } else if (m.planned) {
            g_sc_planned++;
            rs_arg(c, 29, sp0 - 160 - 80 - 256);        // RenderStrips's frame under eModel::Render's: its room for a depth
            replay_model(c, m, local, light, target_id, view_matrix, sp0 - 160 - 80 - 256);
            rs_arg(c, 29, sp0 - 160);
            if (objects) g_frame.obj_stats.models_lists++, g_frame.obj_stats.strips_lists += m.strips;
        } else {
            rs_arg(c, 4, m.model);
            rs_arg(c, 5, local);
            rs_arg(c, 6, light);
            rs_arg(c, 7, m.flags);
            c.r[31].d[0] = 0x150fe0;
            F_0010dc80(c);
        }
    }
    rs_arg(c, 29, sp0);
    c.r[31].d[0] = ra;
}

static void native_scenery_log()
{
    fprintf(g_hle_log, "native: scenery by the port's loop%s: %llu calls, %llu models, %llu of them planned (workers: %d); stuffcheck: %llu compared, %llu not the same\n",
            scenery_on() ? "" : " (off)", (unsigned long long)g_sc_calls, (unsigned long long)g_sc_models, (unsigned long long)g_sc_planned, cores_workers(),
            (unsigned long long)g_sc_checked, (unsigned long long)g_sc_bad);
}

// Both loops on the same memory (as render_strips_check): the game's with the direct output first, everything put back, then the
// port's; the game's 32 MB, the PC's memory past them, the scratchpad and the runs they made compared whole.
// The game's memory as it was, the pages that differ only: a page written though it is the same would lose its watch (memwatch.h),
// and every strip on it would be unknown by its address to whatever runs next.
static void put_back(const u8 *from, size_t total)
{
    for (size_t at = 0; at < total; at += 4096) {
        const size_t n = std::min<size_t>(4096, total - at);
        if (memcmp(g_ram + at, from + at, n)) memcpy(g_ram + at, from + at, n);
    }
}

static void stuff_scenery_check(Ctx &c, void (*orig)(Ctx &))
{
    static std::vector<u8> before, after;
    static u8 spr_before[0x4000], spr_after[0x4000];
    const size_t total = 0x02000000 + (size_t)g_ext_size;
    before.resize(total);
    after.resize(total);
    const Ctx c0 = c;
    const u32 sp = c.r[29].w[0], strips0 = g_added_strips;
    const size_t runs0 = g_runs.size(), ranges0 = g_run_ranges.size(), rstrips0 = g_run_strips.size();
    const u64 dstrips0 = g_direct_strips, druns0 = g_direct_runs;
    const bool eie = g_eie;
    g_eie = false;
    memcpy(before.data(), g_ram, total);
    memcpy(spr_before, g_spr, sizeof spr_before);
    orig(c);
    const Ctx c1 = c;
    memcpy(after.data(), g_ram, total);
    memcpy(spr_after, g_spr, sizeof spr_after);
    const std::vector<DirectRun> runs(g_runs.begin() + (long long)runs0, g_runs.end());
    const std::vector<NativeRange> ranges(g_run_ranges.begin() + (long long)ranges0, g_run_ranges.end());
    const std::vector<RunStrip> rstrips(g_run_strips.begin() + (long long)rstrips0, g_run_strips.end());
    const u32 strips1 = g_added_strips;
    const u64 dstrips1 = g_direct_strips, druns1 = g_direct_runs;
    put_back(before.data(), total);
    memcpy(g_spr, spr_before, sizeof spr_before);
    g_runs.resize(runs0);
    g_run_ranges.resize(ranges0);
    g_run_strips.resize(rstrips0);
    g_added_strips = strips0;
    g_direct_strips = dstrips0;
    g_direct_runs = druns0;
    c = c0;
    stuff_scenery_native(c);
    g_sc_checked++;
    const u8 *stack = host(sp);
    auto dead = [&](const u8 *p) { return stack && p < stack && p >= stack - 0x1800; };
    u32 differ = 0;
    auto compare = [&](const u8 *mine, const u8 *game, size_t bytes, u32 guest, const char *name) {
        if (!memcmp(mine, game, bytes)) return;
        for (size_t i = 0; i < bytes; i += 4) {
            if (!memcmp(mine + i, game + i, 4) || dead(mine + i)) continue;
            if (differ++ < 8) {
                u32 a, b;
                memcpy(&a, mine + i, 4), memcpy(&b, game + i, 4);
                fprintf(g_hle_log, "stuffcheck: %s %08x: the port's %08x, the game's %08x\n", name, guest + (u32)i, a, b);
            }
        }
    };
    compare(g_ram, after.data(), total, 0, "memory");
    compare(g_spr, spr_after, sizeof spr_after, 0x70000000, "scratchpad");
    for (int r : {16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30, 31})
        if (c.r[r].d[0] != c1.r[r].d[0]) differ++, fprintf(g_hle_log, "stuffcheck: register %d: the port's %08x, the game's %08x\n", r, c.r[r].w[0], c1.r[r].w[0]);
    bool same = g_runs.size() - runs0 == runs.size() && g_run_ranges.size() - ranges0 == ranges.size() && g_run_strips.size() - rstrips0 == rstrips.size() &&
                g_added_strips == strips1 && g_direct_strips == dstrips1 && g_direct_runs == druns1;
    for (size_t i = 0; same && i < runs.size(); i++) {
        const DirectRun &a = g_runs[runs0 + i], &b = runs[i];
        same = a.range0 == b.range0 && a.ranges == b.ranges && a.strip0 == b.strip0 && a.strips == b.strips && a.tris == b.tris && a.verts == b.verts &&
               a.generation == b.generation && a.sum == b.sum;
    }
    for (size_t i = 0; same && i < ranges.size(); i++) same = g_run_ranges[ranges0 + i].first == ranges[i].first && g_run_ranges[ranges0 + i].count == ranges[i].count;
    for (size_t i = 0; same && i < rstrips.size(); i++) same = g_run_strips[rstrips0 + i].data == rstrips[i].data && g_run_strips[rstrips0 + i].qwords == rstrips[i].qwords;
    if (!same) differ++, fprintf(g_hle_log, "stuffcheck: the runs: the port's %zu with %zu ranges, the game's loop's %zu with %zu\n", g_runs.size() - runs0,
                                 g_run_ranges.size() - ranges0, runs.size(), ranges.size());
    if (differ) g_sc_bad++;
    if (differ || g_sc_checked % 200 == 0)
        fprintf(g_hle_log, "stuffcheck: %llu calls compared, %llu not the same (this one: %u differences, %zu models, %zu runs)\n", (unsigned long long)g_sc_checked,
                (unsigned long long)g_sc_bad, differ, g_sc.size(), runs.size()),
            fflush(g_hle_log);
    // the game goes on with its own loop's outcome
    put_back(after.data(), total);
    memcpy(g_spr, spr_after, sizeof spr_after);
    g_runs.resize(runs0);
    g_run_ranges.resize(ranges0);
    g_run_strips.resize(rstrips0);
    g_runs.insert(g_runs.end(), runs.begin(), runs.end());
    g_run_ranges.insert(g_run_ranges.end(), ranges.begin(), ranges.end());
    g_run_strips.insert(g_run_strips.end(), rstrips.begin(), rstrips.end());
    g_added_strips = strips1;
    g_direct_strips = dstrips1;
    g_direct_runs = druns1;
    c = c1;
    g_eie = eie;
}

// ---- do the cars depend on one another within a phase of the world's step? (a diagnostic, 2026-11-24) -------------------------
// World::DoTimestep (0x14dcd8) runs each of its phases as a loop over the cars: Car::Think, Drive, BeginMovement, FinishMovement.
// Whether such a loop could be given to several threads is first of all whether its calls depend on their order. HP2_ORDERCHECK=<n>:
// every n-th step, when a phase's loop comes to its first car, the whole loop is run here in the game's order, the memory put back,
// run again in the reverse order, and the two outcomes compared: every word that differs is something one car's call leaves for
// another's, or a place they all write (a scratch buffer, a counter). The memory is put back once more and the game runs its loop
// as ever. The words are counted by address and written to the log at the end of each 20 comparisons.
// The port's own state outside the game's memory (the hooks' statics, the sound's queue) is not put back: the run is a
// diagnostic's, its replay may go out of step.
void native_order_check(Ctx &c, void (*orig)(Ctx &), int which)
{
    static const int every = getenv("HP2_ORDERCHECK") ? atoi(getenv("HP2_ORDERCHECK")) : 0;
    if (every <= 0) return;
    static bool inside;
    if (inside) return;
    const u32 world = c.r[17].w[0];         // the caller's s1
    if (!world || world >= 0x02000000) return;
    // the cars of the phase, in the loop's order: Think goes by four parts of the list (+32, +36, +40), the others from 0 to +28
    const s32 all = (s32)LW(world + 28), a = (s32)LW(world + 32), b = (s32)LW(world + 36), d = (s32)LW(world + 40);
    if (all < 2 || all > 256) return;
    std::vector<u32> cars;
    auto take = [&](s32 from, s32 to) {
        for (s32 i = from; i < to; i++) cars.push_back(LW(world + 44 + (u32)i * 4));
    };
    if (which == 0) take(a, b), take(d, all), take(0, a), take(b, d);
    else take(0, all);
    if (cars.size() < 2 || c.r[4].w[0] != cars[0]) return;
    static const char *const kName[4] = {"Think", "Drive", "BeginMovement", "FinishMovement"};
    static u64 steps[4], done[4], differed[4];
    if (steps[which]++ % (u64)every) return;
    static std::unordered_map<u32, u32> places[4];
    static std::vector<u8> before, forward;
    static u8 spr_before[0x4000], spr_forward[0x4000];
    const size_t total = 0x02000000 + (size_t)g_ext_size;
    before.resize(total);
    forward.resize(total);
    const Ctx c0 = c;
    const bool eie = g_eie;
    g_eie = false;
    inside = true;
    memcpy(before.data(), g_ram, total);
    memcpy(spr_before, g_spr, sizeof spr_before);
    for (size_t i = 0; i < cars.size(); i++) {
        c = c0;
        c.r[4].d[0] = (u64)(s64)(s32)cars[i];
        orig(c);
    }
    memcpy(forward.data(), g_ram, total);
    memcpy(spr_forward, g_spr, sizeof spr_forward);
    put_back(before.data(), total);
    memcpy(g_spr, spr_before, sizeof spr_before);
    for (size_t i = cars.size(); i-- > 0;) {
        c = c0;
        c.r[4].d[0] = (u64)(s64)(s32)cars[i];
        orig(c);
    }
    const u8 *stack = host(c0.r[29].w[0]);
    u32 differ = 0;
    for (size_t at = 0; at < total; at += 4096) {
        if (!memcmp(g_ram + at, forward.data() + at, std::min<size_t>(4096, total - at))) continue;
        for (size_t i = at; i < at + 4096 && i < total; i += 4) {
            if (!memcmp(g_ram + i, forward.data() + i, 4)) continue;
            if (stack && g_ram + i < stack && g_ram + i >= stack - 0x4000) continue;       // the dead stack under the caller
            differ++;
            if (places[which].size() < 20000 || places[which].count((u32)i)) places[which][(u32)i]++;
        }
    }
    for (size_t i = 0; i < sizeof spr_before; i += 4)
        if (memcmp(g_spr + i, spr_forward + i, 4) && !(stack && g_spr + i < stack && g_spr + i >= stack - 0x4000)) differ++, places[which][0x70000000u + (u32)i]++;
    done[which]++;
    differed[which] += differ != 0;
    put_back(before.data(), total);
    memcpy(g_spr, spr_before, sizeof spr_before);
    c = c0;
    g_eie = eie;
    inside = false;
    if (done[which] % 20 == 0) {
        fprintf(g_hle_log, "ordercheck: %s: %llu loops of %zu cars run both ways, %llu came out differently; %zu places in all (this loop: %u words)\n", kName[which],
                (unsigned long long)done[which], cars.size(), (unsigned long long)differed[which], places[which].size(), differ);
        std::vector<std::pair<u32, u32>> top(places[which].begin(), places[which].end());
        std::sort(top.begin(), top.end(), [](const std::pair<u32, u32> &x, const std::pair<u32, u32> &y) { return x.second > y.second; });
        const u32 gp = c.r[28].w[0];
        for (size_t i = 0; i < top.size() && i < 60; i++) {
            const u32 at = top[i].first;
            char what[64] = "";
            for (size_t k = 0; k < cars.size(); k++)
                if (at >= cars[k] && at < cars[k] + 0x900) snprintf(what, sizeof what, " (car %zu +%u)", k, at - cars[k]);
            if (!what[0] && at + 0x8000 >= gp && at < gp + 0x8000) snprintf(what, sizeof what, " (gp%+d)", (int)(at - gp));
            fprintf(g_hle_log, "ordercheck: %s:   %08x%s  %u times\n", kName[which], at, what, top[i].second);
        }
        fflush(g_hle_log);
    }
}

void HOOK_StuffScenery__20GrandSceneryCullInfoP5eView(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NOVISAHEAD") != nullptr;
    Phase timed(PH_SCENERY);
    struct InScenery {
        bool was = g_in_scenery;
        InScenery() { g_in_scenery = true; }
        ~InScenery() { g_in_scenery = was; }
    } in_scenery;
    g_vis_on = false;
    if (scenery_on()) {
        static const int check = getenv("HP2_STUFFCHECK") ? atoi(getenv("HP2_STUFFCHECK")) : 0;
        static u64 calls;
        if (check > 0 && ++calls % (u64)check == 0) stuff_scenery_check(c, orig);
        else stuff_scenery_native(c);
        return;
    }
    if (!off && cores_workers()) {
        const u32 self = c.r[4].w[0], view = c.r[5].w[0], gp = c.r[28].w[0];
        g_vis.clear();
        // the view's part of the table, as StuffScenery finds it: the cull info whose view this is
        const s32 infos = (s32)LW(self + 2080);
        for (s32 i = 0; i < infos; i++) {
            const u32 info = self + (u32)i * 208;
            if (LW(info + 128) != view) continue;
            for (u32 e = LW(info + 136), end = LW(info + 140); e < end; e += 8) {
                const u32 word = LW(e), model = word & ~3u;
                if ((word & 3) == 2) continue;              // wholly in sight: nothing to work out
                const u32 solid = LW(model + 12);
                if (!solid || (LH(solid + 50) & 4096) || LW(solid + 44) || (LW(solid + 168) && LH(model + 22))) continue;
                const u32 matrix = LW(e + 4);
                g_vis.push_back({model, matrix ? matrix : 0x2dc380u, 0, 0, 0, 0, false});
            }
            break;
        }
        if (g_vis.size() >= 48 && LW(gp - 24892) == view) {
            for (auto &r : g_vis_runs) r.clear();
            const size_t n = g_vis.size(), piece = 24;
            jobs_each((int)((n + piece - 1) / piece), [&](int at, int slot) {
                const size_t from = (size_t)at * piece, to = std::min(n, from + piece);
                for (size_t k = from; k < to; k++) vis_ahead(g_vis[k], view, slot & 15);
            });
            g_vis_at = 0;
            g_vis_on = true;
        }
    }
    orig(c);
    g_vis_on = false;
}

void HOOK_DetermineVisibleStrips__6eModelPC8bMatrix4ii(Ctx &c, void (*orig)(Ctx &))
{
    Phase timed(PH_VISIBILITY);
    static const bool check = getenv("HP2_VISCHECK") != nullptr;
    const VisAhead *v = nullptr;
    if (g_vis_on && !c.r[6].w[0] && c.r[7].w[0] == 1) {
        // the game asks in the table's order; a model not taken over is simply not in the list
        const u32 model = c.r[4].w[0], matrix = c.r[5].w[0];
        for (size_t k = g_vis_at, end = std::min(g_vis.size(), g_vis_at + 16); k < end; k++)
            if (g_vis[k].model == model && g_vis[k].matrix == matrix && g_vis[k].ready) {
                v = &g_vis[k];
                g_vis_at = k + 1;
                break;
            }
        if (!v) g_vis_missed++;
    }
    if (g_phases_on) {      // TEMP (HP2_PHASES): how many of the calls find their answer ahead
        static u64 calls, found, at;
        calls++;
        found += v != nullptr;
        if (g_frame_no - at >= 900 && pc_racing()) {
            fprintf(g_hle_log, "visahead: %llu calls a frame, %llu of them answered ahead\n", calls / 900, found / 900);
            calls = found = 0;
            at = g_frame_no;
        }
    }
    if (!v) {
        orig(c);
        return;
    }
    const u32 table = 0x2d0c80;
    const VisRun *runs = g_vis_runs[v->slot].data() + v->first;
    if (check) {
        orig(c);
        g_vis_checked++;
        bool same = c.r[2].w[0] == v->result;
        if (same && v->result) {
            for (u32 i = 0; i < v->count && same; i++)
                same = LW(table + i * 8) == runs[i].strip && LH(table + i * 8 + 4) == runs[i].klass && LH(table + i * 8 + 6) == runs[i].count;
            // SetAllStripsVisible of a model without strips leaves {0, class, 0}: its first word is a zero as the end is
            same = same && LW(table + v->count * 8) == 0;
        } else if (same) {
            same = LW(table) == 0;
        }
        if (!same && g_vis_bad++ < 10)
            fprintf(g_hle_log, "vischeck: model %08x matrix %08x: the port's %u runs (result %u), the game's result %u, first words %08x %08x\n", c.r[4].w[0],
                    c.r[5].w[0], v->count, v->result, c.r[2].w[0], LW(table), LW(table + 8));
        if (g_vis_checked % 20000 == 0)
            fprintf(g_hle_log, "vischeck: %llu answers compared with the game's, %llu differ; %llu calls not found ahead\n", (unsigned long long)g_vis_checked,
                    (unsigned long long)g_vis_bad, (unsigned long long)g_vis_missed);
        return;
    }
    g_vis_used++;
    if (!v->result) {
        SW(table, 0);
        c.r[2].d[0] = 0;
        return;
    }
    for (u32 i = 0; i < v->count; i++) {
        SW(table + i * 8, runs[i].strip);
        SH(table + i * 8 + 4, runs[i].klass);
        SH(table + i * 8 + 6, runs[i].count);
    }
    SW(table + v->count * 8, 0);
    c.r[2].d[0] = 1;
}

static const u32 kViewSections = 256;       // a view's sections at the most (cull_view_native)

static void cull_view_native(Ctx &c)
{
    const u32 self = c.r[4].w[0], cull = c.r[5].w[0], sp0 = c.r[29].w[0], frame = sp0 - 336;
    const u64 ra = c.r[31].d[0];
    // the view's sections, by the game (and HOOK_WhatSectionsShouldWeDraw's more of them): numbers on the stack, kViewSections at the
    // most. The game's CullView keeps 128 in its frame; a longer track of a mod with the far sections of every zone (HOOK_What...)
    // came to 133 on Tropical, and what was past 128 was not drawn (2026-12-15, the user: "raise it to 256"; with hp2.ini's mod_memory).
    // The 512 bytes go below the frame, read before anything else uses that stack.
    const u32 list = frame - 256;
    rs_arg(c, 29, list);
    rs_arg(c, 4, self);
    rs_arg(c, 5, list);
    rs_arg(c, 6, g_cfg.mod_memory ? kViewSections : 128);      // hp2.ini mod_memory, else the game's own 128
    rs_arg(c, 7, cull);
    c.r[31].d[0] = 0x150b3c;
    F_00150950(c);
    const s32 count = (s32)c.r[2].w[0];
    size_t n = 0;
    for (s32 i = 0; i < count && i < (s32)kViewSections; i++) {
        const s32 number = (s32)(s16)LH(list + (u32)i * 2);
        if (number < 0) continue;
        const u32 header = LW(0x2f8fe8 + (u32)number * 4);
        if (!header || !LW(header + 36)) continue;
        if (g_cull_sections.size() <= n) g_cull_sections.emplace_back();
        g_cull_sections[n++].header = header;
    }
    // the size's H: larger for a player's view by the draw distance (HOOK_TreeCull)
    u32 h_bits = LW(cull + 192);
    const bool player = player_view(cull);
    if (g_cfg.draw_distance != 100 && player) {
        float f;
        memcpy(&f, &h_bits, 4);
        f *= g_cfg.draw_distance * 0.01f;
        memcpy(&h_bits, &f, 4);
    }
    const bool max_detail = view_max_detail(LW(cull + 128));
    g_cull_views++;
    g_cull_sections_n += n;
    if (player && n >= 6 && cores_workers()) {
        g_cull_parallel++;
        jobs_each((int)n, [&](int i, int slot) {
            Ctx &w = g_cull_ctx[slot & 15];
            w = c;
            const bool counting = t_das_count;
            t_das_count = false;
            cull_section(w, g_cull_sections[(size_t)i], cull, h_bits, max_detail);
            t_das_count = counting;
        });
    } else {
        Ctx &w = g_cull_ctx[0];
        w = c;
        for (size_t i = 0; i < n; i++) cull_section(w, g_cull_sections[i], cull, h_bits, max_detail);
    }
    // what the game's memory gets, in the game's order
    rs_arg(c, 29, frame - 128);
    for (size_t i = 0; i < n; i++) {
        if (g_irq_pending) ps2_take_interrupts(c);
        g_cull_kept += g_cull_sections[i].kept.size();
        for (const CullKept &k : g_cull_sections[i].kept) cull_keep(c, cull, k, frame - 128);
    }
    rs_arg(c, 29, sp0);
    c.r[31].d[0] = ra;
}

static void cull_view(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NOCULLNATIVE") != nullptr || getenv("HP2_NODASNATIVE") != nullptr || getenv("HP2_DASCHECK") != nullptr;
    static const int check = getenv("HP2_CULLCHECK") ? atoi(getenv("HP2_CULLCHECK")) : 0;
    if (off || g_lod_log) {
        orig(c);
        return;
    }
    if (check > 0) {
        static u64 calls;
        if (++calls % (u64)check == 0) {
            native_ab_check(c, orig, cull_view_native, "CullView");
            return;
        }
    }
    cull_view_native(c);
}

void HOOK_CullView__20GrandSceneryCullInfoP15SceneryCullInfo(Ctx &c, void (*orig)(Ctx &))
{
    static const bool ready = ext_commit(kDrawTableOff, kDrawTableEntries * 8);
    const u32 cull = c.r[5].w[0], table = EXT_BASE + kDrawTableOff, end = table + kDrawTableEntries * 8;
    if (ready) {
        if (LW(cull + 140) == kOldDrawTable) {              // the frame's first view
            SW(cull + 136, table);
            SW(cull + 140, table);
        }
        const u32 cur = LW(cull + 140);
        if (cur >= table && cur < end) SW(cull + 144, end);
    }
    const u32 before_cur = LW(cull + 140);
    const unsigned long long cull_t0 = g_phases_on ? __rdtsc() : 0;
    cull_view(c, orig);
    const u32 cur = LW(cull + 140);
    if (g_phases_on) {      // TEMP (HP2_PHASES): the culling by view, for stage 3 of the plan for more than one core
        static unsigned long long tsc[16], kept[16], calls[16], frames_at;
        const u32 view = LW(cull + 128), id = view ? LW(view) & 15 : 0;
        tsc[id] += __rdtsc() - cull_t0;
        kept[id] += (cur - before_cur) / 8;
        calls[id]++;
        if (g_frame_no - frames_at >= 900 && pc_racing()) {
            unsigned long long all = 0;
            for (int i = 0; i < 16; i++) all += tsc[i];
            fprintf(g_hle_log, "cullviews: %u frames:", (unsigned)(g_frame_no - frames_at));
            for (int i = 0; i < 16; i++)
                if (calls[i]) fprintf(g_hle_log, " view %d: %.1f %% of the culling, %llu calls, %llu objects kept a call;", i, 100.0 * (double)tsc[i] / (double)(all ? all : 1), calls[i], kept[i] / calls[i]);
            fprintf(g_hle_log, "\n");
            memset(tsc, 0, sizeof tsc), memset(kept, 0, sizeof kept), memset(calls, 0, sizeof calls);
            frames_at = g_frame_no;
        }
    }
    {   // TEMP: HP2_VIEWLOG=1, each view's planes and what the culling kept for it
        static const bool on = getenv("HP2_VIEWLOG") != nullptr;
        const u32 view = LW(cull + 128);
        if (on && view && g_frame_no % 120 == 0) {
            float h, hi, nz, fz, fov;
            u32 w;
            w = LW(view + 8), memcpy(&h, &w, 4);
            w = LW(cull + 192), memcpy(&hi, &w, 4);
            w = LW(view + 12), memcpy(&nz, &w, 4);
            w = LW(view + 16), memcpy(&fz, &w, 4);
            w = LW(view + 24), memcpy(&fov, &w, 4);
            fprintf(g_hle_log, "view: frame %u id %u H %g (info %g) near %g far %g fov %g kept %u flags %x\n", g_frame_no, LW(view), h, hi, nz, fz, fov,
                    (cur - before_cur) / 8, LW(cull + 196));
        }
    }
    if (cur >= table && cur <= end) {
        const u32 used = (cur - table) / 8;
        if (used > g_draw_table_peak) g_draw_table_peak = used;
        if (cur == end) {
            static bool told;
            if (!told) fprintf(g_hle_log, "native: the scenery's draw table is full (%u entries)\n", kDrawTableEntries);
            told = true;
        }
    }
}

// ---- the frame malloc buffers ---------------------------------------------------------------
// eDmaDataList::AddData and the rest of a frame's lists take their nodes from one of two halves (bMalloc'd, 1.6 MB each on the PS2);
// when a half is full, AddData adds nothing (FrameMallocFailed). The draw distance and the most detailed models take a race to 1.3 MB of
// it at 200 %, more at 400 %. So the halves live in the PC's memory past 32 MB (ps2.h): 32 MB each, and a frame that still ran out
// doubles them for the next ones, up to 46 MB each. A half grows in place (each has its 46 MB of addresses), so what the other half's
// frame holds does not move. (Until 2026-12-15 64 MB growing to 96: the most a frame took in the limits' log is 1.42 MB at 600 %, and
// the addresses went to the heap's second part, ps2.h kExtHeapOff.) Past them the heap's part, then the scenery's draw table (HOOK_CullView).
static const u32 kFrameHalfStart = 32u << 20, kFrameHalfMax = 46u << 20;
static_assert(2 * kFrameHalfMax <= kExtHeapOff, "the frame halves run into the heap's second part");
static_assert(kExtHeapOff + kExtHeapBytes <= kDrawTableOff, "the heap's second part runs into the scenery's draw table");
static bool g_frame_ext;
static u32 g_frame_mem_peak;                // the most a frame took of its half, for the limits' log

static bool frame_halves(u32 size)
{
    return ext_commit(0, size) && ext_commit(kFrameHalfMax, size);
}

void HOOK_eAllocateFrameMallocBuffers__FUi(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], wanted = c.r[4].w[0];
    if (!frame_halves(kFrameHalfStart)) {
        fprintf(g_hle_log, "native: no memory past 32 MB, the frame buffers are the game's (%u bytes)\n", wanted);
        orig(c);
        return;
    }
    const u32 a = EXT_BASE, b = EXT_BASE + kFrameHalfMax;
    SW(gp - 19320, a);                                      // FrameMemoryBuffer[0]
    SW(gp - 19316, b);                                      // FrameMemoryBuffer[1]
    SW(gp - 19392, kFrameHalfStart);                        // FrameMemoryBufferSize
    SW(gp - 19388, a);                                      // CurrentBufferPos
    SW(gp - 19384, a + kFrameHalfStart);                    // CurrentBufferEnd
    SW(gp - 19376, 0);                                      // FrameMallocAllocNum
    g_frame_ext = true;
    fprintf(g_hle_log, "native: frame buffers 2 x %u MB past 32 MB (the game asked for %u bytes)\n", kFrameHalfStart >> 20, wanted);
}

void HOOK_eFreeFrameMallocBuffers__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_frame_ext) {
        orig(c);
        return;
    }
    const u32 gp = c.r[28].w[0];
    for (int off : {19320, 19316, 19392, 19388, 19384, 19376}) SW(gp - (u32)off, 0);
    g_frame_ext = false;                                    // the memory stays committed for the next allocation
}

void HOOK_eSwapFrameMallocBuffers__Fv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0];
    if (g_frame_ext) {                                      // what this frame took of its half (the limits' log)
        const u32 size = LW(gp - 19392), pos = LW(gp - 19388), end = LW(gp - 19384);
        if (end >= pos && end - pos <= size) {
            const u32 used = size - (end - pos) + (LW(gp - 19372) ? LW(gp - 19368) : 0);
            if (used > g_frame_mem_peak) g_frame_mem_peak = used;
        }
    }
    if (g_frame_ext && LW(gp - 19372)) {                    // FrameMallocFailed: this frame lost some of its lists
        const u32 size = LW(gp - 19392), short_by = LW(gp - 19368);
        u32 grown = size;
        while (grown < kFrameHalfMax && grown < size + short_by * 2) grown = std::min(grown * 2, kFrameHalfMax);
        if (grown > size && frame_halves(grown)) {
            SW(gp - 19392, grown);
            fprintf(g_hle_log, "native: a frame's lists ran %u bytes past %u MB, the frame buffers are now 2 x %u MB\n", short_by, size >> 20,
                    grown >> 20);
        } else {
            static bool told;
            if (!told) fprintf(g_hle_log, "native: a frame's lists ran %u bytes past %u MB, the frame buffers cannot grow\n", short_by, size >> 20);
            told = true;
        }
    }
    orig(c);
}

// ---- the limits' log ----------------------------------------------------------------------------------
// Every buffer and table of a fixed size, the port's and the game's: how full it got at its fullest, against its size. One line
// in speed.log each 1800 frames of a race, and only when one of them has got fuller than the last line said (the user,
// 2026-11-17; step 1 of the plan for mods with more in them, handoff.md). What each is and what happens past its end is in
// handoff.md, "Опись буферов". The renderer's own come from its thread (g_native_limits); those that grow show the size they
// have grown to.
static void limits_frame(Ctx &c)
{
    if (!pc_racing()) return;
    static u32 frames, cache_peak, cars_peak, heap_free = ~0u, heap_largest = ~0u;
    const u32 gp = c.r[28].w[0];
    if (g_cache_top > cache_peak) cache_peak = g_cache_top;
    if (g_shadow_cars.size() > cars_peak) cars_peak = (u32)g_shadow_cars.size();
    if (frames % 64 == 0) {                 // the game's heap: bCountFreeMemory, bLargestMalloc (they only read)
        const u32 free_now = pc_call(0x257988, 0), largest = pc_call(0x2579b0, 0);
        if (free_now < heap_free) heap_free = free_now;
        if (largest < heap_largest) heap_largest = largest;
    }
    if (++frames % 1800) return;
    struct Row {
        const char *name;
        u64 used, cap;
        int kind;                           // 0 a count, 1 bytes (shown in MB), 2 bytes of which the least left counts
    };
    // the game's slot pools of particles (afxInit): MostNumAllocatedSlots and TotalNumSlots
    u64 pool_used[3] = {}, pool_cap[3] = {};
    for (int i = 0; i < 3; i++)
        if (const u32 pool = LW(gp - 23528 + (u32)i * 4)) pool_used[i] = LW(pool + 0x1c), pool_cap[i] = LW(pool + 0x2c);
    const auto lim = [](int id, bool cap) { return cap ? g_native_limits[id].cap.load() : g_native_limits[id].peak.load(); };
    const Row rows[] = {
        {"frame memory", g_frame_mem_peak, g_frame_ext ? LW(gp - 19392) : 0, 1},
        {"scenery table", g_draw_table_peak, kDrawTableEntries, 0},
        {"vertex cache", cache_peak, g_cache_cap, 0},
        {"own vertices", lim(NL_OWN_VERTS, false), lim(NL_OWN_VERTS, true), 1},
        {"lights", lim(NL_LIGHTS, false), lim(NL_LIGHTS, true), 0},
        {"merged draws", lim(NL_MERGE_DRAWS, false), lim(NL_MERGE_DRAWS, true), 0},
        {"merged ranges", lim(NL_MERGE_CMDS, false), lim(NL_MERGE_CMDS, true), 0},
        {"textures", lim(NL_TEXTURES, false), lim(NL_TEXTURES, true), 0},
        {"texture staging", lim(NL_STAGING, false), lim(NL_STAGING, true), 1},
        {"depth read", lim(NL_DEPTH, false), lim(NL_DEPTH, true), 1},
        {"palette rows", lim(NL_PALETTES, false), lim(NL_PALETTES, true), 0},
        {"shadow cells", cars_peak, (u64)kShadowCells, 0},
        {"heap least free", heap_free, 0, 2},
        {"heap least largest block", heap_largest, 0, 2},
        {"particles", pool_used[0], pool_cap[0], 0},
        {"particle groups", pool_used[1], pool_cap[1], 0},
        {"emitters", pool_used[2], pool_cap[2], 0},
    };
    const int n = (int)(sizeof rows / sizeof rows[0]);
    static u64 told[sizeof rows / sizeof rows[0]];
    static bool first = true;
    bool news = first;
    for (int i = 0; i < n; i++) news |= rows[i].kind == 2 ? rows[i].used < told[i] : rows[i].used > told[i];
    if (!news) return;
    first = false;
    fprintf(g_hle_log, "limits: frame %u, draw distance %d, picture aspect %d:", g_frame_no, g_cfg.draw_distance, native_aspect());
    for (int i = 0; i < n; i++) {
        const Row &r = rows[i];
        const char *mark = r.kind != 2 && r.used > told[i] && told[i] ? " (up)" : "";
        if (r.kind == 0)
            fprintf(g_hle_log, " %s %llu of %llu%s;", r.name, (unsigned long long)r.used, (unsigned long long)r.cap, mark);
        else if (r.kind == 1)
            fprintf(g_hle_log, " %s %.2f of %.1f MB%s;", r.name, (double)r.used / 1048576.0, (double)r.cap / 1048576.0, mark);
        else
            fprintf(g_hle_log, " %s %.2f MB;", r.name, (double)r.used / 1048576.0);
        told[i] = r.used;
    }
    fprintf(g_hle_log, " the cache emptied %llu times\n", (unsigned long long)g_cache_flushes);
    fflush(g_hle_log);
}

void HOOK_eDisplayFrame__Fv(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    set_frame_rate(c);
    speed_log(c);
    pc_paint_buttons();         // the device changes in a race too
#ifdef HP2_DEBUGCAM
    {
        void pc_photo_before_draw();
        pc_photo_before_draw();     // Photo Mode, a trial build's: the lens of the replays' views
    }
#endif
    g_span_last.swap(g_span_now);
    g_span_now.clear();
    g_anchor_now.clear();
    {
        const u32 screen = pc_screen_hash();
        g_carsel_2p = !pc_racing() && (screen == kCarSelect2P || screen == kCarSelectOther);
        const bool was = g_carsel_now;          // (a window over it, a question, keeps its frame: pcmenu.cpp, window_parts)
        g_carsel_now = !pc_racing() && (screen == kCarSelectScreen || screen == kCarSelect2P || screen == kCarSelectOther ||
                                        (was && (pc_popup_screen(screen) || pc_popup_up())));
    }
    // The two players' car select: each showroom's car to the screen's middle (the user, 2026-11-27, "variant 2": the specs and names
    // by the left edge, the strip and the colours by the right, the cars in the middle). In 4:3 the car stands right of the middle,
    // about a tenth of the 4:3 picture's width (from his picture: 138 px of a 1440 px 4:3 block on 1920); the widened view keeps it
    // so many pixels off, so its 3D moves by that much to the left: 2 x 0.096 x f of the view's -1..1. The view's right edge then
    // shows that much of nothing (the showroom is dark there).
    {
        const float f = native_narrow(), sh = g_carsel_2p && f < 1.0f ? -0.192f * f : 0.0f;
        g_frame.view_shift[1] = g_frame.view_shift[2] = sh;
        g_frame.view_shifted = false;
    }
    {   // (a window over it, the track's blurb or a question, keeps its frame: pcmenu.cpp, window_parts)
        const u32 screen = pc_screen_hash();
        const bool was = g_tracksel_now;
        g_tracksel_now = !pc_racing() && (screen == kTrackSelectScreen || (was && (screen == 0xa744ba7b || pc_popup_screen(screen) || pc_popup_up())));
    }
    {
        const u32 screen = pc_screen_hash();
        const bool was = g_wide_menu_now;
        g_wide_menu_now = !pc_racing() && (pc_wide_menu(screen) || (was && (pc_popup_screen(screen) || pc_popup_up())));
    }
    g_title_now = !pc_racing() && ((pc_screen_hash() == kTitleScreen && pc_title_waiting()) || pc_loading_screen());
    g_frame.wide = native_narrow() < 1 && (pc_racing() || g_carsel_now || g_tracksel_now || g_wide_menu_now || g_title_now);
    g_frame.state = (uint8_t)((pc_racing() ? 1 : 0) | (pc_pause_menu() ? 2 : 0) | (pc_replay_playing() ? 4 : 0) | (pc_loading_screen() ? 8 : 0));
    g_frame_wide_now = g_frame.wide;
    mid_frame();
    g_frame.doubled = g_double_now;
    g_frame.pictures = g_double_now ? pc_picture_rate() : 0;
    // Reflections at High go by the frame rate chosen (the user, 2026-11-14): at 120 the mirror and the cars' reflections are drawn
    // for the picture between too
    g_frame.mid_views = g_double_now && g_cfg.reflections == 2;
    car_detail();
    reflections_schedule();
    // TEMP diagnostics (HP2_FRAMEMEM=1): the frame malloc buffer and the mirror's draws, for the mirror that shows only the sky
    static const bool diag = getenv("HP2_FRAMEMEM") != nullptr;
    if (diag) {
        const u32 gp = c.r[28].w[0];
        static u32 peak, fails, last_fail_frame;
        u32 used = LW(gp - 19312), failed = LW(gp - 19372), fail = LW(gp - 19368);
        if (used > peak) peak = used;
        if (failed) {
            fails++;
            if (g_frame_no - last_fail_frame >= 30) {
                fprintf(g_hle_log, "framemem: FAILED frame %u: %u bytes short (frames failed so far %u), used %u of %u\n", g_frame_no, fail, fails,
                        LW(gp - 19388) - LW(gp - 19320), LW(gp - 19392));
                fflush(g_hle_log);
                last_fail_frame = g_frame_no;
            }
        }
        if (g_frame_no % 300 == 0) {
            fprintf(g_hle_log, "framemem: frame %u half %u used %u peak %u failed frames %u maxfail %u free %u largest %u dd %d detail %d, scenery table peak %u (the PS2's 4200)\n", g_frame_no,
                    LW(gp - 19392), used, peak, fails, LW(gp - 19364), pc_call(0x257988, 0), pc_call(0x2579b0, 0), g_cfg.draw_distance, g_cfg.max_detail, g_draw_table_peak);
            fflush(g_hle_log);
        }
    }
    {
        Phase timed(PH_DISPLAY);
        orig(c);
    }
    phase_view(-1);
    phase_frame();
    if (diag && pc_racing()) {
        u32 draws = 0, verts = 0;
        for (const NativeDraw &d : g_frame.draws)
            if (d.target == 7) draws++, verts += d.count;
        static u32 last_low;
        if ((draws < 12 && g_frame_no - last_low >= 30) || g_frame_no % 300 == 0) {
            fprintf(g_hle_log, "mirror: frame %u draws %u vertices %u%s\n", g_frame_no, draws, verts, draws < 12 ? "  <-- few" : "");
            fflush(g_hle_log);
            if (draws < 12) last_low = g_frame_no;
        }
    }
    limits_frame(c);
    native_end_frame();
}

