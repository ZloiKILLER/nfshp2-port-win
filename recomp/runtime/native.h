// The renderer (work/gsvk/README.md): the game's draw lists on Vulkan, without VU1 and the GS.
#pragma once
void native_notice_saved();     // "SAVED" over the picture for a moment
#include <atomic>
#include <cstdint>
#include <cstdlib>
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
// A growing array of plain values whose new room is handed out as it is: std::vector's resize clears it first, and the two million
// indices of a heavy frame were each written twice.
template <typename T> struct NativeRaw {
    T *p = nullptr;
    size_t n = 0, cap = 0;
    NativeRaw() = default;
    NativeRaw(const NativeRaw &) = delete;
    NativeRaw &operator=(const NativeRaw &) = delete;
    NativeRaw(NativeRaw &&o) noexcept : p(o.p), n(o.n), cap(o.cap) { o.p = nullptr, o.n = o.cap = 0; }
    NativeRaw &operator=(NativeRaw &&o) noexcept
    {
        if (this != &o) {
            free(p);
            p = o.p, n = o.n, cap = o.cap;
            o.p = nullptr, o.n = o.cap = 0;
        }
        return *this;
    }
    ~NativeRaw() { free(p); }
    size_t size() const { return n; }
    const T *data() const { return p; }
    void clear() { n = 0; }
    T *grow(size_t more)                    // room for `more` at the end, not cleared
    {
        if (n + more > cap) {
            cap = (n + more) * 2 > 65536 ? (n + more) * 2 : 65536;
            p = (T *)realloc(p, cap * sizeof(T));
        }
        T *at = p + n;
        n += more;
        return at;
    }
};

struct NativeTexture {
    int w = 0, h = 0;               // the GS's: 2^TW, 2^TH, what ST 1.0 means. The image's own size can be less
    int image_w = 0, image_h = 0;
    int levels = 1;                 // the game's own
    int gpu_levels = 1;             // what the GPU's image has: the game's, or all of them down to one texel (native_vk's more_levels)
    std::vector<uint32_t> px;       // while it is decoded: the levels one after another. They leave with its NativeTexUpload
    bool glyphs = false;              // a sheet of glyphs (FONT_*, BUTTONSOUT): each quad of it is sampled inside its own cell (native.cpp, rect_quads)
    uint32_t sum = 0, frame = 0;
    // the pixels' and the palette's sum as last made, and what vouches that their bytes are still those (native_texture_now, memwatch.h)
    uint32_t raw_sum = 0, raw_bytes = 0;
    uint64_t raw_stamp = 0;
    bool raw_watched = false;
    bool repeat_s = false, repeat_t = false, mag_linear = true, min_linear = true, mip_linear = false;
    bool upscaled = false;          // a replacement larger than the game's: the GPU's filter, the GS's levels do not fit it
    bool loaded = false;            // its pixels were handed over for the GPU and the renderer has not let it go since (g_native_tex_mutex)
    void *vk = nullptr;             // native_vk.cpp's, read and written on the renderer's thread only
    // (build 49) a larger picture that does not change, as replace_texture keeps it: px is empty then, and these are its levels;
    // they leave with its NativeTexUpload, and the GPU has one image of them for every texture they are (native_vk.cpp, SharedImg)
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
    int gpu_levels = 1;             // what the GPU's image gets: the game's, or all of them down to one texel (native_vk's more_levels)
    bool repeat_s = false, repeat_t = false, mag_linear = true, min_linear = true, mip_linear = false;
};
// the game's thread stamps a texture it asks for and reads `loaded`, the renderer's lets one go by that stamp: both under this
extern std::mutex g_native_tex_mutex;
void native_texture_take_uploads(std::vector<NativeTexUpload> &out);    // what was decoded since the last call, in order
uint16_t native_tex_mode(const NativeTexture &t);                       // the sampling's bits a draw carries (NativeDraw::tex_mode)
const uint16_t kNativeTexGrid = 0x8000;     // NativeDraw::tex_mode: the menu's grid drawn by native.frag's grid_texel, not sampled
// The menus' wide pilot (native.cpp, the car select screen): a Flailer object's part of a wide picture, 0 by the left edge, 1 by the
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
void native_texture_watch_stats(uint64_t *vouched, uint64_t *summed, uint64_t *bad);

enum NativeBlend {
    NB_OPAQUE,      // ALPHA 0x0a: Cs
    NB_ALPHA,       // 0x44: (Cs - Cd) A + Cd
    NB_ADD,         // 0x48: Cs A + Cd
    NB_SUB,         // 0x42: Cd - Cs A
    NB_DEST,        // 0x58: Cs Ad + Cd, with the frame's alpha
    NB_LERP_DEST,   // 0x54: (Cs - Cd) Ad + Cd
    NB_KEEP,        // 0x40: Cd, and As into the frame's alpha
    NB_COUNT
};

enum { NATIVE_RT_MIRROR = 7, NATIVE_RT_PREVIOUS = 100 };   // the last frame, what DisplayBlendPrevious reads

// What a view's clip matrices are made of besides a draw's own local-world matrix: the target's matrix pack (its four quads p, its two
// quads q) and the target's half size and depth scale. A frame's, a few of them (native.cpp, "the clip matrix made later").
struct NativePack {
    float p[16], q[8];
    int half_w, half_h;
    float z_scale;
};

// The scene's catalog (native_vk.cpp, "the scene's catalog", 2026-12-11): a view's camera as the frame has it. A still draw of the
// world's strips there has its clip matrix as v times its local-world matrix (clip_matrix_host is the pack's rows taken apart by
// sums, the same for the product as for the pack alone), and halfway between two frames vmid times it (mid_matrix: the mean of
// the frame before's and this one's).
struct NativeCam {
    float v[16];                            // clip_matrix_host of the pack alone
    float vmid[16];                         // 0.5 (the frame before's + v), when has_mid
    bool has_mid = false;
    uint8_t target = 0;                     // the game's TARGET_ID of its draws
};
struct NativeMat {
    float m[16];
};

// a run of triangles drawn with one matrix (the clip matrix: GS pixels around the target's middle)
struct NativeDraw {
    float clip[16];                         // (clip_local: the local-world matrix, till native_frame_clips makes the product in its place)
    uint32_t first, count;
    bool depth_write;                       // bit 1 of the texture's mode (bWriteZ, eGetZWriteState)
    bool alpha_test;                        // bit 0 clear: alpha GREATER 0x30
    uint8_t blend;                          // NativeBlend
    float blend_fix;                        // the blend's factor if it is ALPHA's FIX (0x80 is 1.0), else -1
    float scroll_s, scroll_t;
    // the scroll's way in the frame (TextureInfo's smooth scroll, ScrollType 1; 0 for none or the stepped one): the pictures between
    // take back what of it is still to come, 1 - f of it (native_vk.cpp, scroll_back; 2026-12-11, the user's "все анимации")
    float scroll_ds = 0, scroll_dt = 0;
    NativeTexture *tex;                     // null: none, or not one yet
    uint16_t tex_mode = 0;                  // its sampling as the frame's lists found it (native_tex_mode): the renderer reads these, not the
    bool tex_upscaled = false, tex_min_linear = false;      // texture, which the game's thread is by then decoding the next frame into
    uint8_t tex_min_a = 0;                  // the texture's least alpha (NativeTexture::min_a), and the least of the strips' vertices'
    uint8_t vmin_a = 0;                     // (0: not known): what says the alpha test can never fail (native_frame_clips)
    int rt;                                 // >= 0: the texture is a picture of this renderer's, NATIVE_RT_*
    bool depth_test;                        // the target's ZTST is not ALWAYS
    float snap_x, snap_y;                   // half the target in GS pixels for what VU1 transforms, else 0
    float view[4];                          // where the target is in the picture, GS pixels (Player 2's half of the screen)
    uint8_t tfx;                            // TEX0's: 0 modulate, 1 decal, 2 highlight, 3 highlight2
    uint8_t lod_l;                          // TEX1's L
    uint8_t target;                         // the game's TARGET_ID: 1 the player's view, 8..13 the envmap views
    uint32_t flags;                         // vi07 of the strips (16 bits): 0x80 lit, 0x40 road, 0x100 sphere map, 4 gloss map; 0x10000: the
                                            // port's own particles (native.vert's PARTICLE)
    int light;                              // into NativeFrame::lights, -1: none
    bool indexed = false;                   // a strip's: first and count are into NativeFrame::indices, else into NativeFrame::vertices
    uint32_t ranges = 0;                    // a strip's, drawn by ranges: this many of NativeFrame::ranges from `first`; count is their sum
    bool has_mid = false;                   // clip_mid is there: the draw halfway from the frame before (NativeFrame::doubled)
    bool q_one = false;                     // a GIF packet's draw with Q 1 at every vertex (mid_direct): the GS's level is K alone, also
                                            // in a picture between frames, whose matrix gives it a W of its own (native_vk.cpp, kTexQOne)
    bool clip_local = false;                // clip is not made yet: it holds the local-world matrix, and pack says which NativePack
    uint16_t pack = 0;
    float clip_mid[16];
    // A car's part that turns on the car, a wheel (native.cpp, mid_spin): a picture between two frames at f turns it back by
    // (1 - f) of spin_angle about spin_axis through spin_c, and slides it by (1 - f) of spin_par, all in the part's own space.
    bool spin = false;
    float spin_axis[3], spin_angle, spin_c[3], spin_par[3];
    bool mid_verts = false;                 // particles: the picture between draws the vertices from mid_first instead, with clip
    uint32_t mid_first = 0;
    bool car = false;                       // drawn by CarRenderInfo::Render (its nodes, MidOwner): Ambient Occlusion's world goes before it
    bool blur = false;                      // the game's speed blur (DisplayBlendPrevious, the radial blur): Bloom goes before it
    uint32_t order = 0;                     // Particles: High's balls: their group's place in the game's lists of groups (native_vk.cpp
                                            // draws a view's smoke in this order, not the depth sort's)
    // The scene's catalog (native_vk.cpp): a still draw of the world's strips (no car's, not moved since the frame before): its
    // camera, cam - 1 of NativeFrame::cams, and its local-world matrix, local - 1 of NativeFrame::locals; 0: none. cat_key: what
    // the draw is, for the catalog (native_frame_clips); 0, 0: not one of the catalog's. cat_rec: its record there, as the workers
    // found it (0: none yet)
    uint16_t cam = 0;
    uint32_t local = 0;
    // a car's part the catalog may keep (2026-12-11, builds 2-4): the Car it is on (CarRenderInfo::pCar; 0: none, the world's, or
    // HP2_CATCARS=0). Its record holds the frame's matrices themselves (clip, clip_mid), written once a frame
    uint32_t owner = 0;
    uint64_t cat_key[2] = {0, 0};
    uint32_t cat_rec = 0;
    // the world's objects by the card (NativeObjBin): this draw is the bin obj - 1 of NativeFrame::obj_bins, its strips picked and
    // written by the card; its state is its texture's in its view (count: the bin's strips, no geometry of its own)
    uint32_t obj = 0;
};

// Vertices of the GPU's buffer one after another (the cache below dyn_base, this frame's own from it): a strip, or several that lie one
// after another there. A strip's indices were never more than "the next vertex", so a draw of strips is a few of these and no indices.
struct NativeRange {
    uint32_t first, count;
};

// a run of strips new to the GPU's vertex cache: fresh[src, src + count) goes to the cache at dst
struct NativeFreshRun {
    uint32_t dst, src, count;
};

// What VU1's lighter had: 18 quads (eLightContext), then 4 (the material)
struct NativeLight {
    float q[22][4];
};

// what the game lays over the view between two draws, without geometry of its own
// (FX_AO_WORLD: 5 is HP2_DRAWPROF's soft sprites' depth copy, which is no effect of the lists)
// (FX_BLOOM: Bloom, NFS ProStreet's, at the end of a view's 3D: native.cpp bloom_end, native_vk.cpp draw_bloom)
// (FX_PREV: no effect, the copy of the picture the next frame's DisplayBlendPrevious reads, at the end of the views' 3D, before
// the 2D: native.cpp prev_end, native_vk.cpp prev_take)
enum NativeFxKind { FX_FOG, FX_GREY, FX_DOF, FX_SHADOW, FX_AO, FX_AO_WORLD = 6, FX_BLOOM = 7, FX_PREV = 9 };     // (8 was the wheels' blur: parked 2026-12-15, work/parked/wheelblur)
struct NativeFx {
    uint32_t at;                            // the draws before it in NativeFrame::draws are under it
    uint8_t kind;
    uint8_t target;                         // FX_SHADOW: the view's number; its shadows are NativeFrame::shadows' with that target
    bool darken;                            // the fog's mode 1: Cd As
    float rect[4];                          // the view in the target's pixels: x, y, w, h over 512 x 448
    uint32_t palette[256];                  // by Z >> 8, RGBA with the GS's bytes
    float m[16];                            // FX_AO: the picture's (x, y, depth, 1) to the world with the camera at 0
    bool world;                             // FX_AO: its view's FX_AO_WORLD came before it (a copy of the depth with no car in it yet)
#ifdef HP2_DEBUGCAM
    uint8_t photo;                          // FX_GREY: Photo Mode's filter instead (photomode.cpp), 0 none
    uint8_t photo_fx;                       // and its own effect: 1 Film Grain, 2 Letterbox (native_post.frag)
#endif
};

// Shadows: High (native.cpp). A car's draw once more as the sun sees it, into the car's cell of the shadow map
struct NativeShadowCaster {
    uint32_t draw;                          // of NativeFrame::draws
    uint16_t cell;
    uint16_t glass;                         // not 0: the car's glass, which goes into the glass's own half of the map (a faint shadow)
    float clip[16];
    // (stage 8, 2026-12-12) a car's part drawn by the card (native.cpp, obj_car_casters): its geometry its own, NativeFrame::ranges
    // [first, first + ranges) (its job's pieces of the registry, the part whole), verts their indices; `draw` the bin's draw, whose
    // texture's state the alpha test takes. ranges 0: the draw's geometry
    uint32_t first = 0, ranges = 0, verts = 0;
};
// a shadow laid over a view by the picture's depth (native_shadow.frag)
struct NativeShadow {
    uint8_t kind;                           // 0 the patch under a car, with its texture; 1 the car's outline from the sun, its cell of the map;
                                            // 3 the light its tunnel lamps lose to it (Very High): `block` says where in NativeFrame::lights
                                            // (native.cpp, lamps_pick), `to` takes the picture to the world
    uint8_t target;                         // the view's: 1, 2 the players', 7 the mirror
    uint16_t cell;
    bool has_mid;
    float to[16], to_mid[16];               // the picture's (x, y, depth, 1) to the shadow's (u, v, the third); and halfway to this frame
    float view[4];                          // the view in the target, GS pixels (as NativeDraw::view)
    float colour[4];                        // kind 0: the polygon's colour over 128; kind 1: a is the shadow's strength
    float base, low, high;                  // kind 0: the polygon's height, and how far below and above it the shadow still lies
    float size;                             // the car's length over the view's width where it stands
    NativeTexture *tex;                     // kind 0
    float box[4];                           // where in the view it can fall at all: left, top, right, bottom, each -1..1 (shadow_end)
    float metres[2];                        // kind 0: the patch's size along u and along v; kind 1: the cell's across and along the ray
    uint32_t block;                         // kind 3: its lamps' first quad in the lights (L[] of the shaders), 22 to a light
    float soft;                             // kind 1: how far the soft edge reaches at its widest, in the cell's own 0..1; its `low`
                                            // is the narrowest, its `high` how much wider it gets for each 1 of the third the car is above
    // HP2_SHADOWDEBUG=1 (native.cpp, "the shadows' colours"): whose shadow it is, the car's number among the frame's plus 1 (0: not
    // known), and how far a place is above the car's lowest point: that height = dot(dbg_row, (the shadow's own x, y, third, 1))
    uint16_t dbg_car;
    float dbg_row[4];
    // kind 1 (the new renderer's, 2026-12-16): the world to the shadow's own space (x, y 0..1 over the cell, the third 0..1 along the
    // ray), the frame's; and the car's outline as the sun sees it, left, top, right, bottom in that x and y (native.cpp, shadow_sun)
    float space[16];
    float foot[4];
};

struct NativeDepthRect {
    int x, y, w, h;                         // GS pixels
};

// ---- the world's objects by the card (2026-12-11, stages 3 and 4 of the user's plan of 15:33: "ПОЧЕМУ ТЫ ПОСТОЯННО ОТКАТЫВАЕШЬСЯ ОТ
// МОЕГО ПЛАНА???", "пункты 3 и 4 можешь сейчас сделать?") -------------------------------------------------------------------------
// The world's models are kept on the card while their section is (native.cpp, obj_model: each opaque strip's box and its place in
// the vertex cache, the registry), the game's thread hands the card each model in sight as an object (its matrices) and its strips of
// one texture, material and kind as a job, and the card picks the strips in sight itself (native_objects.comp: the game's
// DetermineVisibleStrips, each strip's box against the view) and writes their draws. The game's lists get one node for a texture's
// jobs in a view (a bin), where the strips' nodes went, so the textures keep the game's order; the bin is drawn there in one call.
// A registered piece (2026-12-11 21:00, the user's "Да, делай" after his Intel run: a command a strip was too many): strips of one
// group that lie one after another in the vertex cache, up to 32, as one draw: its box (its strips' boxes' box) in the model's space,
// its indices in the cache, and its strips' own records [sub0, sub0 + subn) of the registry (a piece of one strip: itself). The card
// draws a piece whole where its box is wholly in sight or every strip of it is, else the runs of its strips in sight (the same
// triangles as strip by strip, in the same order).
// (2026-12-11 23:45, stage 4 of the plan: the models with a back-face cone) index: the strip's number in its model (a piece of more
// than one: its first's), the bit of the object's cone test (NativeObjInst::cone) the card reads for it
struct NativeObjStrip {
    float lo[3];
    uint32_t first;
    float hi[3];
    uint32_t count;
    uint32_t sub0, subn;
    uint32_t index, pad;
};
// an object in a view: its model's matrix times the view's screen matrix (CalculateLocalToScreenClip: the strips' boxes go against
// it), and whether the model is wholly in sight (no strip tested)
// (2026-12-11 23:45) cone: 0, or 1 + the place in NativeFrame::obj_cone of a bit for each strip of the model, 1 where the game's
// BackfaceCullVisibleStrips keeps it (a model with a back-face cone, in the view across its edge or drawn all: the game's tests,
// native.cpp's cone_bits); dist: how far the model's box's middle is ahead (W of the screen matrix: the opaque objects near to
// far, stage 7); target: the game's TARGET_ID of the view
struct NativeObjInst {
    float screen[16];
    uint32_t all, cone;
    float dist;
    uint32_t target;
};
// (2026-12-15, stage A build 2) a car's part that turns on the car between frames, a wheel: its turn in its own space in the frame
// (native.cpp, spin_solve), by which a picture between turns it back (native_vk.cpp, spin_back): NativeDraw::spin's numbers
struct NativeSpin {
    float axis[3], angle, c[3], par[3];
};
// an object's strips of one texture, material and kind: [strip0, strip0 + n) of the registry; the light pair the game's lists would
// have given them (its index among the frame's lights, made as the bin's node is read; -1: none), their vi07 bits, the object's
// local-world matrix (local - 1 of NativeFrame::locals), and the bin
struct NativeObjJob {
    uint32_t inst, strip0, n, bin;
    uint32_t ctx, mat;                      // the eLightContext and the light material's quads (the game's addresses)
    int32_t light;
    uint32_t flags, local;
    uint32_t next;                          // the bin's next job (the game's thread links them), UINT32_MAX: the last
    uint32_t min_a;                         // the least alpha of its strips' vertices (the bin's draw's vmin_a)
    uint32_t cmds;                          // the most draws its pieces can make (a piece's: 1, or the runs of its strips)
    uint32_t idx;                           // its pieces' indices (the most the card writes of it into an index list)
    uint32_t local_mid;                     // (stage 4, 23:45) an object that moves: its matrix halfway to the frame before's (local_mid - 1
                                            // of NativeFrame::locals; native.vert's mid 3), 0: still
    // (stage 8, 2026-12-12 02:00) a car's job: the matrices the stream makes for the car's own draws, the frame's and halfway
    // (clip_at - 1, clip_mid_at - 1 of NativeFrame::locals; native.vert's mid 0 / 1), so that what the stream draws over the body has
    // its very depth; 0: the camera apart (mid 2 / 3)
    uint32_t clip_at = 0, clip_mid_at = 0;
    // (2026-12-15, stage A build 2) a car's part turning on the car with pictures between frames: spin_at - 1 of NativeFrame::obj_spins,
    // each picture's matrix made by the renderer as the stream's wheel's (native_vk.cpp, job_spin_clip); 0: none
    uint32_t spin_at = 0;
};
// a bin: one texture's jobs in one view, of one kind of passes, drawn where its node is in that texture's list. draw: its draw (+1),
// 0 if its node was not read; job0, out0: where its jobs are in NativeFrame::obj_order and its commands in the card's buffer
// (native_vk.cpp, obj_layout)
struct NativeObjBin {
    uint32_t first = UINT32_MAX, last = UINT32_MAX;     // its jobs, linked
    uint32_t jobs = 0, strips = 0;          // strips: its pieces
    uint32_t draw = 0;
    uint32_t job0 = 0, out0 = UINT32_MAX;
    uint32_t cmds = 0;                      // the most draws its pieces can make: its place in the card's commands from out0
    uint32_t e0 = 0, gpu = UINT32_MAX;      // its pieces' place among the frame's; its number among the bins the card has (its count)
    uint32_t idx = 0;                       // its jobs' indices
    uint32_t part0 = 0, parts = 0;          // drawn as index lists: its parts in NativeFrame::obj_parts (each a command of the card's)
};
// 2026-12-11 21:40 (the user's "Список + без записи кэша"): a bin drawn as one call. The card writes the indices of its pieces in sight
// one after another (native.vert's PULL: the vertex's place in an index's low bits, the object's number in the part above them) and
// one command a part; a part is up to kObjPartJobs of the bin's jobs (the bits above a vertex's place: 7 for a buffer of 1 GB)
struct NativeObjPart {
    uint32_t e0, n;                         // its pieces
    uint32_t io0, icap;                     // its indices' place in the card's list and their most
    uint32_t job0;                          // its first job's place in NativeFrame::obj_order (its DrawData: kCatCap + it)
};
static const uint32_t kObjPartJobs = 127;
// the most of each a frame (the game's thread keeps under them: what would go over goes the old way)
static const uint32_t kObjJobCap = 1u << 15, kObjInstCap = 1u << 15, kObjStripCap = 1u << 18, kObjCmdCap = 1u << 18;
static const uint32_t kObjIdxCap = 1u << 23;        // the index lists' room a frame (32 MB)
static const uint32_t kObjConeCap = 1u << 16;       // the objects' cone bits' words a frame (after the objects in the card's buffer)
// what the frame's objects were (the log's line)
struct NativeObjStats {
    uint32_t models_card = 0, models_lists = 0, strips_lists = 0, alpha_lists = 0;      // by the card; by the game's lists (strips)
    uint32_t moved = 0, registered = 0, reg_failed = 0, resets = 0, no_cam = 0;
    uint32_t reg_strips = 0, reg_pieces = 0;        // the strips registered and the pieces they made
    // stage 6 (2026-12-11 22:40): the world's transparent strips sorted by the port, not the game's alpha keys (native.cpp, AlphaEntry):
    // queued; drawn before one of the game's keys; drawn after a target's last key (or a target with none); the game's keys of the
    // walks; queued and not drawn (no walk came)
    uint32_t alpha_port = 0, alpha_merged = 0, alpha_after = 0, alpha_keys = 0, alpha_lost = 0;
    // what still goes the PS2's way (2026-12-11 22:40): the models the game's own eModel::Render draws into its lists, and their strips
    // at most (before its test of them), by who asks: the scenery's loop (animated and other unplanned models), the cars, the rest
    // (RenderWorldObjects, the drivers, the scenes)
    uint32_t game_models[3] = {0, 0, 0}, game_strips[3] = {0, 0, 0};
    // stage 4's end (2026-12-11 23:45): the scenery's models that were the game's eModel::Render's and are the card's objects now, by
    // what kept them off it: a rigid animation (its matrix made by the game's SetupRigidAnimation each frame), a vertex animation (its
    // frame's model by SetupVertexAnimation), a back-face cone (the game's test of it by the port), a matrix of its own that moved (as
    // the game's draws: halfway between frames); and those that stay the lists' (a replacement texture table)
    uint32_t anim_rigid = 0, anim_vertex = 0, cone_models = 0, moved_card = 0, replaced = 0;
    // stage 8 (2026-12-12, the cars as objects): the cars' RenderStrips calls whose opaque strips the card drew, their jobs; the calls
    // kept on the stream by why: blended, a model the registry cannot have (a back-face cone, no room, its memory unwatchable), a texture
    // not as registered (its alpha or gloss), a part turning on the car with pictures between frames (a wheel), no room this frame;
    // the car models whose memory kept changing (the stream's for half a minute)
    uint32_t car_calls = 0, car_jobs = 0, car_stream[5] = {0, 0, 0, 0, 0}, car_churn = 0;
    // (2026-12-12 02:00) the calls the registry has not, by why (native.cpp, kCarRefused); the cars' jobs with the stream's matrices
    uint32_t car_refused[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, car_baked = 0;
    // (2026-12-15, stage A of the plan of 2026-12-15) the cars' calls the card drew by the game's own table of their strips in sight
    // (DetermineVisibleStrips's, its back-face cone's test too), of them a model's with a back-face cone; the bytes of the cars' models
    // read this frame to see them changed (the pages their own calls write, and the pages written too often to watch)
    uint32_t car_table = 0, car_cone = 0, car_hashed = 0;
    // (2026-12-15, stage A build 2) the cars' calls of a part turning on the car with pictures between frames that the card drew turned
    // back for each picture; and those whose turn could not be made out (the halfway matrix alone, as the stream's draw had it)
    uint32_t car_spin = 0, car_spin_plain = 0;
    // (2026-12-15, stage B) the strips registered with the road's shine or a sphere map, and of them those with a seam (native.cpp,
    // strip_has_seam: they keep the PS2's passes)
    uint32_t shine_strips = 0, seam_strips = 0;
};


struct NativeFrame {
    std::vector<NativeVertex> vertices;     // this frame's own: the 2D and the GIF packets, and strips the cache had no room for
    NativeRaw<uint32_t> indices;            // the strips': into the GPU's buffer, the cache below dyn_base, this frame's vertices from it.
                                            // Only with HP2_INDEXED=1 (the way before the ranges, kept for comparing)
    NativeRaw<NativeRange> ranges;          // the strips' vertices as ranges of that buffer, a draw's one after another
    std::vector<NativePack> packs;          // for the draws whose clip matrix the renderer's thread makes (NativeDraw::clip_local)
    std::vector<NativeCam> cams;            // the scene's catalog: the views' cameras and the still draws' local matrices (NativeDraw::cam,
    std::vector<NativeMat> locals;          // NativeDraw::local)
    bool geo_indexed = false;               // the ranges are ranges of indices there (native.cpp, "the strips' triangles by indices"): the
                                            // buffer read as 32-bit words from its start, each the number of a vertex of it
    size_t strip_vertices = 0;              // the strips' vertices in all: the count the logs give
    std::vector<NativeVertex> fresh;        // the strips the cache gets this frame
    std::vector<NativeFreshRun> fresh_runs;
    uint32_t dyn_base = 0;                  // where vertices start in the GPU's buffer, as the indices were made: the cache's size
    uint32_t epoch = 0;                     // g_native_epoch as the game's thread knew it when it made the frame: a frame made for a cache the
                                            // GPU no longer has (an older epoch) is not drawn
    uint32_t cache_top = 0;                 // the cache's vertices in use as the frame was made
    uint32_t cache_short = 0;               // not 0: the cache had no room. The strips' vertices that found none in this frame, or
                                            // what it held when it was emptied for room before it: the GPU's buffer then grows
                                            // (native_vk.cpp, vertices_grow)
    uint32_t number = 0;                    // the game's count of frames
    bool dumping = false;                   // F11, HP2_SHOTSTEPS: this frame's picture is wanted
    std::vector<NativeTexUpload> uploads;   // the textures decoded for this frame
    double list_ms = 0, tex_ms = 0;         // the game's thread on this frame's lists, and on decoding textures (HP2_NATIVELOG's long frames)
    uint32_t tex_decoded = 0;
    std::vector<NativeDraw> draws;
    std::vector<NativeLight> lights;
    std::vector<NativeFx> fx;
    NativeTexture *road_specular = nullptr;  // pTextureInfoSpecularFalloff: the second pass of bit 0x40
    NativeTexture *env_override = nullptr;  // in the frontend, CARSELECTENVMAP: what the third pass of bit 0x100 reads there
    uint16_t road_mode = 0, env_mode = 0;   // their native_tex_mode
    bool chrome = false;                    // the race's sphere map pass lays the map on as it is (the Chrome Cars cheat): native.cpp
#ifdef HP2_DEBUGCAM
    bool photo_chrome = false;              // Photo Mode's own Chrome Cars (photomode.cpp): the map over the paint, the colour kept
#endif
    uint8_t samples[6 * 49 * 28];           // ReflectionSamples, BackReflectionSamples: the fold's grids, as the game had them at the
    uint8_t back_samples[4 * 49 * 28];      // frame's end
    bool env_linear = true;                 // the envmap views' MMag
    bool wide = false;                      // this frame fills the picture; the menus keep to 4:3 in the middle of it
    bool movie_bars = false;                // the window white round the 4:3 picture: the frame draws the EA logo (movie_hd.h, movie_white_now)
    // A view's 3D moved across, in its own -1..1 (the two players' car select: each showroom's car to the screen's middle, the user's
    // choice of 2026-11-27); 0 for the rest. Put into the 3D draws' clip matrices once, by native_frame_clips (view_shifted).
    float view_shift[3] = {};
    bool view_shifted = false;
    bool doubled = false;                   // more pictures a second than frames: drawn several times, each at its place between the
    int pictures = 0;                       // frame before and this one (clip_mid and clip give the line); so many a second are asked
    bool queued = false;                    // handed over while the renderer may still have the frame before in hand (native.cpp's
    double made_s = 0;                      // hand_over, the queue of one): then made_s is when, on the performance counter, in seconds
    float step_s = 0;                       // how long the game says this frame is, in real seconds (its own real time step): what the
                                            // pictures between the frame before and this one are spread over; 0: not known
    bool mid_views = false;                 // and the mirror and the cars' reflections are drawn for the picture between too (Reflections: High)
    std::vector<NativeDepthRect> depth_rects;   // eTransferZBufferRect's: what the next frame's FetchVRAM wants of this frame's depth
    uint32_t handed = 0;                    // hand_over's count of the frames: which one's depth native_depth_sent says is on its way
    std::vector<NativeShadowCaster> casters;    // Shadows: High
    std::vector<NativeShadow> shadows;
    uint8_t shadow_level = 0;               // the setting as the frame was made
    uint8_t state = 0;                      // the game as the frame was made (2026-12-16, the log's conditions): 1 racing, 2 the pause menu, 4 a replay, 8 loading
    uint32_t rvm_shadow_at = 0xffffffffu;   // the mirror's shadows go over its draws before this one of NativeFrame::draws, under the rest
    // the world's objects by the card (above NativeObjStrip): the registry's strips written this frame (obj_put_at[i] is obj_put[i]'s
    // place), the objects, their jobs, the bins, and the jobs in the bins' order (native_vk.cpp, obj_layout)
    std::vector<NativeObjStrip> obj_put;
    std::vector<uint32_t> obj_put_at;
    std::vector<NativeObjInst> obj_insts;
    std::vector<uint32_t> obj_cone;         // the objects' cone bits (NativeObjInst::cone)
    std::vector<float> obj_size;            // each object's box's radius over how far it is (the occluders, stage 7)
    std::vector<NativeObjJob> obj_jobs;
    std::vector<NativeSpin> obj_spins;      // (stage A build 2) the car jobs' turns (NativeObjJob::spin_at)
    std::vector<NativeObjBin> obj_bins;
    std::vector<uint32_t> obj_order;
    uint32_t obj_strips = 0;                // the commands' places of the bins drawn (obj_layout)
    uint32_t obj_pieces = 0, obj_gpu_bins = 0;      // their pieces, and the bins the card has
    std::vector<NativeObjPart> obj_parts;   // drawn as index lists: the bins' parts, in the bins' order
    uint32_t obj_idx = 0;                   // their indices' room
    NativeObjStats obj_stats;
};

// The limits' log (native.cpp, limits_frame: speed.log's "limits:" line): how full each of the renderer's buffers got at its
// fullest, and its size as it is now. The renderer's thread writes, the game's reads.
enum NativeLimitId { NL_OWN_VERTS, NL_LIGHTS, NL_MERGE_DRAWS, NL_MERGE_CMDS, NL_TEXTURES, NL_STAGING, NL_DEPTH, NL_PALETTES, NL_COUNT };
struct NativeLimit {
    std::atomic<uint64_t> peak{0}, cap{0};
};
extern NativeLimit g_native_limits[NL_COUNT];
inline void native_limit(int id, uint64_t used, uint64_t cap)
{
    NativeLimit &l = g_native_limits[id];
    if (used > l.peak.load(std::memory_order_relaxed)) l.peak.store(used, std::memory_order_relaxed);
    l.cap.store(cap, std::memory_order_relaxed);
}
// a frame's lights at most: the port's own (the particles' tables) stop there; the renderer's buffer of them grows up to it
static const uint32_t kNativeLightsMost = 1u << 17;

struct Ctx;
uint32_t native_particles_begin(Ctx &c);    // around AcidEffectSystem::RenderEffects (phase.cpp)
void native_particles_end(Ctx &c, uint32_t from);
void native_read_list(uint32_t list);       // an eDmaDataList as AttachDmaDataListMain gets it
void native_end_frame();
NativeTexture *native_texture(uint32_t texture_info, uint32_t frame);
// native_texture gave this one in this frame or the one before: nothing to decode
bool native_texture_recent(uint32_t texture_info, uint32_t frame);
// Textures that will be asked for this frame and may never have been decoded: those that were not are decoded now, by the workers,
// and native_texture takes the pixels when it comes to them (if the texture is still what it was). The game's thread, between lists.
void native_textures_ahead(const uint32_t *texture_infos, size_t count, uint32_t frame);
uint32_t native_vk_cache_vertices();        // the GPU's vertex cache, in vertices: 0 without one
void native_texture_take_time(double &ms, uint32_t &decoded);   // the time native_texture decoded in since the last call

// native_vk.cpp
// The frame drawn and shown. On the renderer's thread (native.cpp's hand-over), or the game's with HP2_RENDERSYNC=1. Its uploads are taken.
bool native_vk_draw(NativeFrame &frame);
// Counts up each time the GPU's vertex cache stops being what the game's thread was told it is: a frame that did not get to the GPU, the
// renderer made again for other settings. The game's thread empties its side when it sees a new value, and the frames made before that
// are not drawn.
extern std::atomic<uint32_t> g_native_epoch;
// the scene's catalog is drawn by the renderer (native_vk.cpp sets it): the game's thread then gives the still draws their cameras
extern std::atomic<bool> g_native_catalog;
// and the world's objects by the card (native_vk.cpp sets it when its pass is made): the game's thread then registers the models
extern std::atomic<bool> g_native_objects;
void native_render_wait();                  // the game's thread: until the renderer's has no frame in hand
// The renderer's thread: the frame's depth rects are with the GPU on a fence of their own (native_vk.cpp, depth_send_early), the
// rest of the frame still to come. The game's thread that waits for that frame's depth goes on from here (native.cpp, depth_settle).
void native_depth_sent(uint32_t handed);
// The renderer's thread: it is being made again for other settings (true) or is done (false). Meanwhile the game's thread does not
// wait for it at the hand-over (native.cpp, hand_over): its frames are not drawn, their textures go with the next one.
void native_rebuild_mark(bool on);
float native_narrow();                      // 4:3 over the race's aspect: 1 or less
void native_vk_gpus(std::vector<std::string> &names, std::string &now);    // the graphics cards there are, and the one that draws
bool native_vk_d3d11();                    // D3D11 draws (vk_d3d11.cpp), not Vulkan
void native_vk_cache_exit();               // the window closes: the pipelines' cache written to its file (only then, 2026-12-11 21:40)
int native_vk_works();                     // Vulkan starts here: 1 yes, 0 no, -1 not known yet (Resolution > Renderer's list)
int native_vk_check_run();                 // main's first question: a start for the Vulkan check gives its answer (0 / 1), else -1
double native_vk_clock();                  // the performance counter, in seconds: the clock the pictures are placed by
int native_vk_screen_hz();                  // the refresh rate of the screen the window is on, 0: not known
int native_vk_screen_pace();                // the refreshes a second it really takes: that rate, or fewer by the count (native_vk.cpp)
int native_vk_width43();                    // the picture's 4:3 middle in pixels (what the menus' 640 come to), 0: not made yet
void native_vk_picture(int &w, int &h);     // the picture's size in pixels, 0 0: not made yet
// this frame: the object (the menus' running line, printed whole and left where it stands) is drawn `gone` pixels of the picture to
// the left of its place, as one piece, cut to `place` pixels from its first letter (0: it does not run now); `moved`: of them since the
// frame before; `home`: where the line starts, in the menus' 640 across (native.cpp, the running lines)
void native_hud_whole(uint32_t object, float moved, float gone, float place, float home, float lo = 0, float hi = 0);
bool native_player_car_drawn();
// The HUD on a wide picture: the part a Flailer object is put by, from the table of the layout (hud_anchors.h; pcmenu.cpp
// gives them as the object's file loads). k: 0 the left edge, 0.5 the middle, 1 the right edge; x, mid: where the layout has
// the object and the middle of its box there (640 across); kind 0: by k and how far it is from x now, 1: k wherever it is,
// 2: between two places, ax with ak and bx with bk. No part: none of them any more (the file is gone).
struct NativeHudPart {
    float k, x, mid, ax, ak, bx, bk;
    uint8_t kind;
};
void native_hud_part(uint32_t object, const NativeHudPart *part);
void native_frame_clips(NativeFrame &frame);    // the renderer's thread, before it draws the frame: the clip matrices left to it
bool native_vk_geo_ok();                    // the GPU takes any 32-bit index (asked once the renderer is set up; false till then)             // the last frame drew the first player's car (the race's 3D is up)
int native_aspect();                        // that aspect, 0: 4:3, else the picture's width over its height times 10000: this frame's
void native_dump_next();                    // TEMP (HP2_F11DUMP): the frame after next dumped, its draws and pictures
bool native_dumping_now();
// the last frame's depth over a rect of depth_rects, the GS's PSMZ24 words: false if it has not been read
// (idle: the renderer has no frame in hand and the last one's rects are read as they are; else what the renderer kept of the
// last frame it has done, which may be the frame before the last and its rect a little off)
bool native_vk_depth(const NativeDepthRect &r, uint32_t *out, bool idle = true);
