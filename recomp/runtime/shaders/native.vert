#version 450
// The native renderer: what VU1's strip programs did to a vertex (src/vu/vu1MicroCode.dsm). A strip is drawn up
// to three times: u.pass 0 the strip, 1 the road's specular, 2 the sphere map.
// Colour is linear on the screen on the GS: times w here, times 1/w in the fragment shader. ST is perspective correct.
layout(push_constant) uniform Push {
    mat4 clip;
    vec2 scroll;
    float alpha_test;   // 1: the GS's alpha GREATER 0x30, AFAIL KEEP
    float blend_alpha;  // >= 0: the blend's fixed factor; -1 As; -2 no blending; -3 the frame's alpha; -4 the mask for -3's lerp
    float textured;
    int light;          // into L, -1: none
    int flags;          // vi07: 0x80 light, 0x40 road, 0x100 sphere map, 4 gloss map in alpha
    int pass;
    int tfx;
    float lod_l;
    int bits16;
    int tex_mode;
    vec2 snap;          // half the target in GS pixels, if the vertices are to land on the GS's sixteenths of a pixel
    int merged;         // not 0: the draw is one of a run sent in one call; its matrix and its light are D[gl_InstanceIndex]'s
    float between;      // where this picture is between the last step of the game's and this one: 1 is this one; below 0: D[0]'s (below)
} u;
// a merged draw's own: what differs between the draws of a run (native_vk.cpp, draw_target)
struct DrawData {
    mat4 clip;
    int light;
    int flags;          // the working build: the draw's own vi07 bits (the low 16), the run's push constants have the port's
    int tex;            // BINDLESS, u.merged & 2: the draw's texture, its place in native.frag's array
    int tex_hi;         // and tex_mode's bits that are the texture's: the last level, the size (kTexHi)
    float lod_l;        // and its L
    float scroll_ds, scroll_dt;     // a smooth scroll's way in the frame (native_vk.cpp, scroll_moves): 1 - f of it taken off
    int mid;            // 1: clip is the frame's matrix and clip_mid the halfway one: the picture's is made here (picture_mix)
                        // 2: clip is the draw's local-world matrix, u.clip its view's camera in this picture (the scene's catalog)
                        // 3: as 2, the draw moving: clip_mid its local-world matrix halfway (the world's objects by the card)
    mat4 clip_mid;
};
layout(std430, set = 1, binding = 1) readonly buffer Draws { DrawData D[]; };
// The frame's commands written once and drawn again for each picture between two of the game's steps (native_vk.cpp, "written
// once", 2026-12-03): the picture's place is then no push constant of the draw's but D[0]'s first number, which the renderer
// writes for each picture (u.between -1). The same number either way, so the same vertices.
float picture_f()
{
    if (u.between < 0.0) return D[0].clip[0][0];      // (a branch: D is read only where it is the frame's)
    return u.between;
}
// A piece's draw that moves (DrawData::mid, 2026-12-11, the user's "давай попробуем"): its matrix in this picture, made of the frame's
// and the halfway one as native_vk.cpp's picture_clip made it for each picture: the same sums in the same order, none fused
// (precise), so the same matrix
mat4 picture_mix(mat4 mid, mat4 now)
{
    precise float t = 2.0 * picture_f() - 1.0;
    precise float s = 1.0 - t;
    mat4 r;
    for (int c = 0; c < 4; c++) {
        precise vec4 col = mid[c] * s + now[c] * t;
        r[c] = col;
    }
    return r;
}
// The scene's catalog (native_vk.cpp, 2026-12-11): a still draw of the world's has its local-world matrix in its DrawData (mid 2) and
// its view's camera for this picture in the run's push constant: its matrix is the camera times its own, each column the same sums
// in the same order in every variant (precise: none fused)
mat4 camera_times(mat4 cam, mat4 local)
{
    mat4 r;
    for (int c = 0; c < 4; c++) {
        precise vec4 col = cam[0] * local[c][0] + cam[1] * local[c][1] + cam[2] * local[c][2] + cam[3] * local[c][3];
        r[c] = col;
    }
    return r;
}
// VU1 memory from 860 (eLightContext) and from 848 (the material), by quads, for each light of the frame
layout(std430, set = 1, binding = 0) readonly buffer Lights { vec4 L[]; };
#ifdef PULL
// PULL (2026-12-11, the user's "S1 и S2 одной сборкой"): a run of draws as one draw of the GPU's. Its indices were written by
// native_pull.comp, each the vertex's place in the buffer in its low bits (u.merged >> 8 of them) and the draw's number within the
// call above them; the vertex is read here from the buffer itself (main), as the vertex input would read it. A run's draws have no
// second copy of their vertices, so the second binding's attributes are the vertex's own (draw_target: mid_off 0 in a run).
// The buffer is the light set's binding 2 (native_vk.cpp, pull_begin: each set's written again when the buffer is another).
layout(std430, set = 1, binding = 2) readonly buffer Verts { uint V[]; };
vec3 a_pos;
vec4 a_col;
vec2 a_st;
vec4 a_nrm;
float a_w;
vec3 a_pos_mid;
float a_mid_r;
vec4 a_col_mid;
vec2 a_st_mid;
int g_draw_i;                               // the draw's DrawData: the call's first instance and the draw's number within the call
#define DRAW_I g_draw_i
// R8G8B8A8_UNORM's and _SNORM's conversion as the vertex input's, c / 255 and max(c / 127, -1) to the nearest float, in integers:
// c * (1.0 / 255.0) is a bit off for 126 of the 256 bytes, and a float division need not be exact (checked on the host for all of
// them: these give the correctly rounded quotient for every byte)
float un8(uint c)
{
    if (c == 0u) return 0.0;
    if (c == 255u) return 1.0;
    int m = findMSB(c), e = m - 8;
    uint n = c << uint(31 - m), q = n / 255u, r = n - q * 255u;
    if (2u * r > 255u) q++;
    if (q == 0x1000000u) {
        q >>= 1;
        e++;
    }
    return uintBitsToFloat(uint(e + 127) << 23 | (q & 0x7fffffu));
}
float sn8(uint b)
{
    int c = int(b << 24) >> 24;
    if (c <= -127) return -1.0;
    if (c == 0) return 0.0;
    uint a = uint(abs(c)), bits = 0x3f800000u;
    if (a != 127u) {
        int m = findMSB(a), e = m - 7;
        uint n = a << uint(30 - m), q = n / 127u, r = n - q * 127u;
        if (2u * r > 127u) q++;
        if (q == 0x1000000u) {
            q >>= 1;
            e++;
        }
        bits = uint(e + 127) << 23 | (q & 0x7fffffu);
    }
    return uintBitsToFloat(c < 0 ? bits | 0x80000000u : bits);
}
#else
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_col;
layout(location = 2) in vec2 a_st;
layout(location = 3) in vec4 a_nrm;
layout(location = 4) in float a_w;
layout(location = 5) in vec3 a_pos_mid;     // where the vertex is in the picture halfway to this frame: itself, but for the draws with a second copy
layout(location = 6) in float a_mid_r;      // MID_W's draws: the second copy's own (its w): the sprite's distance now over the halfway one's
layout(location = 7) in vec4 a_col_mid;     // MID_W's draws: the second copy's colour, the sprite's as it was halfway (its age then)
layout(location = 8) in vec2 a_st_mid;      // SHEET's draws: the second copy's s and t, the particle's cell of the sheet a frame before
#define DRAW_I gl_InstanceIndex
#endif
layout(location = 0) out vec4 v_col;
layout(location = 1) out vec2 v_st;
layout(location = 2) out float v_k;
layout(location = 3) out float v_far;
// A particle of the port's as a ball of smoke, for native.frag's SOFT (the other fragment shaders do not read these):
//   v_soft  xy where in the sprite, -1..1 each way; z how far its middle is from the camera, w its radius, both in metres (w 0: no ball)
//   v_cam   the view's depth: the GS's Z / W of a point d metres ahead is (x d + y) / (z d + w)
//   v_cam2  x: Z / W is 2 + the depth buffer's value times this; y: how far ahead the nearest the view shows is, in metres
layout(location = 4) out vec4 v_soft;
layout(location = 5) flat out vec4 v_cam;
layout(location = 6) flat out vec2 v_cam2;
// a glyph's own rectangle of the texture, s0 t0 s1 t1 (native.cpp, rect_quads): native.frag samples inside it; z <= x: none
layout(location = 7) flat out vec4 v_rect;
// The working build (work/smoke, 2026-12-02, the user's "Расчёты на спрайт"): what soft_share has the same for the whole sprite,
// worked out here once instead of at each of its pixels (only the port's sprites of the game's particles, SOFT_2D; x < 0: none):
//   v_sprite  x: the share's weight, smoothstep(0.15, 0.6, radius); y: the factor for the nearest, clamp((z - nearest) / radius, 0, 1);
//             zw: the depth buffer's values for which what is there lies past the ball's back (and before 10^6 m), with a margin:
//             the share's own part for the depth is 1 to the bit there, so it needs no division
//   v_qone    1: the draw's W is 1 at every vertex (its matrix's last row 0 0 0 1), so the level's log2(1 / Q) is 0 at every pixel
layout(location = 8) flat out vec4 v_sprite;
layout(location = 9) flat out float v_qone;
layout(location = 12) out vec2 v_sheet_st;          // SHEET: the frame before's cell of the sheet at this vertex
layout(location = 13) flat out float v_sheet_w;     // and how much of it is laid over the frame's (0: none, not read)
#if defined(BINDLESS) || defined(TEXWIN)
// native.frag's texture (its place in the array) and tex_mode, and lod_l: the push constants', or a run's draw's own (u.merged & 2)
layout(location = 10) flat out ivec2 v_tex;
layout(location = 11) flat out float v_lod;
#endif
#ifdef BINDLESS
// native.frag's one pass of stage B (2026-12-15; native_vk.cpp, draw_passes): the sphere map's place and colour, made as for its own
// pass (u.pass 2), for the first pass that has it in it (u.flags ONEPASS, u.lod_l's bits say it is the sphere map)
layout(location = 14) out vec2 v_st2;
layout(location = 15) out vec4 v_col2;
const int ONEPASS = 0x40000000;
#endif
invariant gl_Position;

const int COLOUR = 0, DIR = 4, EYE = 12, ENV = 14, MAT = 18, QUADS = 22;
// VU1's fast inverse root, from its memory at 668
const vec2 root = vec2(-0.5, intBitsToFloat(0x4ebe6189));

// VU1's fast power: m x^p as the float whose bits are p bits(x) + b; a logarithm, straight between powers of two
float fast_pow(float x, float p, float b)
{
    return intBitsToFloat(int(float(floatBitsToInt(x)) * p + b));
}

// ---- Particles: High (native.cpp, "the port's own particles") --------------------------------------------------------
// The vertex is a particle as it was born, and one corner of its sprite:
//   a_pos   where it was born                       a_st.x  the clock then (its low 16 bits), in the game's 1/1024 s
//   a_nrm   xyz its direction (127 is 1), w corner  a_st.y  its life in those ticks
//   a_w     its speed (128 is 1 m/s)                a_col   its angle (low byte, high byte), its share of the car's way, its frame
// The block at L[b] (native.cpp, gpu_block) has the view and the emitter. Everything else is done here, for the time of this
// picture: the game's own steps from its birth (AcidEffectSystem::DoTimeStep, 0x128718: the drag by the square of the speed along
// each axis, gravity, then the speed cut to a word and the direction to three bytes, which is what slows the game's smoke down),
// each as long as the game's was (their lengths in seconds are in L too, the latest first: native.cpp, gpu_table), then the sprite
// as AcidEffectSystem::RenderEffects (0x128da0) makes it, with nothing cut to the GS's grid.
const int PARTICLE = 0x10000;        // above the 16 bits of vi07
const int SOFT_FRONT = 0x20000;      // the renderer's: this draw is made with native.frag's SOFT (native_vk.cpp, draw_target)
const int SOFT_DROP = 0x2000000;     // the renderer's, Particles: Optimized (native_vk.cpp, kSoftDropFlag): a ball that would come out
                                     // (0, 0, 0, 0) at every pixel (native.frag's soft_none: radius 0.61 m or more, its middle no further
                                     // than the nearest the view shows) is not drawn at all; the frame's alpha it would zero is not read
const int RECT = 0x80000;           // a draw of glyphs (native.cpp, kRectFlag): a vertex's normal bytes have its quad's rectangle's
                                     // place in L + 1, 7 bits of each, x lowest; 0 none
const int SHEET = 0x10000000;        // the port's sprites, some of whose particles have another cell of the sheet than the frame before
                                     // (native.cpp, kSheetFlag): the frame before's cell over the frame's by 1 - f in the pictures between
const int MID_W = 0x8000000;         // the 2D layer's objects on the way (a_mid_r 1: the straight line; a_col_mid its colour halfway) and
                                     // sprites of particles with a second copy halfway (native.cpp, kMidWFlag): the picture between goes
                                     // from that copy to the frame's place as the world's strips do, by the clip space's straight line,
                                     // the division by the distance last. a_mid_r is the distance now over the halfway one (1: none).
                                     // A sprite's vertices are places on the screen, and a straight line there, from halfway to
                                     // the frame and on before halfway, left a smoke ball near the camera up to a tenth of the picture
                                     // and half a metre deep off the world at the pictures early in a frame, back at each frame's own:
                                     // at 144 a second, where a frame's first picture is at a twelfth of it, near smoke shook at 60
                                     // (the user, 2026-12-10). At 120 no picture is before halfway, so it never showed there.
const int SOFT_2D = 0x40000;         // a draw of the port's sprites of the game's own particles (native.cpp, kSoft2dFlag): a_nrm.xy is
                                     // the sprite's corner, -1 or 1 each way, a_w its radius in metres, and L at its light has the view's

// C5 (2026-12-17, the user's «Да, всё вместе»): the run's own switches as a constant of the scene's variants (native_vk.cpp,
// vert_kind): 1 PARTICLE, 2 SOFT_FRONT, 4 SOFT_2D, 8 RECT, 16 SOFT_DROP, 32 MID_W, 64 SHEET, 128 the sphere map's pass, 256 one pass
// with the sphere map. A variant has only its kind's code; -1 (the base pipelines): the push constants' branches as before. Each is
// a bit of u.flags or u.pass the whole run has the same, so a run is never split by it.
layout(constant_id = 20) const int V_KIND = -1;
bool vk_on(int bit, int flag) { return V_KIND >= 0 ? (V_KIND & bit) != 0 : (u.flags & flag) != 0; }
bool vk_pass2() { return V_KIND >= 0 ? (V_KIND & 128) != 0 : u.pass == 2; }

// Drawn as a ball, a sprite is tested against the depth at the ball's front, not at its middle: at its middle the road would still
// cut it, at half strength. The fragment shader fades it out before that. The depth for the vertex, as the game cuts a sprite's.
// fine: the sprite's depth is uncut (native.cpp, g_soft_fine: the GS's cut goes in steps of metres far off), and so is the front's
float soft_front(vec4 cam, float nearest, float middle, float radius, int shift, float z, bool fine)
{
    float front = max(middle - radius * smoothstep(0.15, 0.6, radius), nearest);
    float under = cam.z * front + cam.w;
    if (!(abs(under) > 1.0e-20)) return z;
    float zw = clamp((cam.x * front + cam.y) / under, 2.0, 3.9999995);
    if (fine) return max(float(floatBitsToInt(zw) & 0x0fffffff) * exp2(-float(shift + 24)), z);
    return max(float(((floatBitsToInt(zw) & 0x0fffffff) >> shift) & 0xffffff) / 16777216.0, z);
}
void particle(mat4 clip, int b)
{
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);       // not shown: a sprite's six vertices all come here, and it has no area
    v_col = vec4(0.0);
    v_st = vec2(0.0);
    v_k = 0.0;
    v_far = 0.0;
    v_soft = vec4(0.0);
    v_cam = vec4(0.0);
    v_cam2 = vec2(0.0);
    v_rect = vec4(0.0);
    v_sprite = vec4(-1.0);
    v_qone = 0.0;
#ifdef CLIP_FAR
    gl_ClipDistance[0] = 0.0;
#endif
    float f = picture_f();
    vec4 clock = L[b + 28];         // the clock a frame before (16 bits of it), the ticks since, the sheet's ticks a frame, its cells less one
    vec4 hist = L[b + 32];          // the steps: where their lengths are in L, how many are there, how many of them this frame added; 1/127
    float life = a_st.y;
    float age1 = mod(clock.x + clock.y - a_st.x + 65536.0, 65536.0);       // its age as the frame itself shows it
    if (age1 > 60000.0) return;     // all but a whole turn of the clock: not born yet
    float age = age1 - (1.0 - f) * clock.y;
    if (age < 0.0 || age >= life) return;
    vec4 k0 = L[b + 27];            // the emitter's Life, Gravity, Drag; how much narrower a sprite is on the wide picture
    int table = int(hist.x), have = int(hist.y), since = int(hist.z);
    // how many steps it has lived through: back from the latest till their ticks make its age
    int n = 0;
    float ticks = 0.0, seconds = 1.0 / 60.0;
    while (ticks + 0.5 < age1 && n < 4096) {
        if (n < have) seconds = L[table + (n >> 2)][n & 3];
        ticks += max(float(int(seconds * 1024.0)), 1.0);
        n++;
    }
    // and through them, the oldest first. `was` is where it stood when the frame before was shown
    vec3 pos = a_pos, was = a_pos;
    vec3 d = round(a_nrm.xyz * 127.0);
    float sp = a_w;
    for (int j = n - 1; j >= 0; j--) {
        if (j == since - 1) was = pos;
        int at_ = min(j, have - 1);
        float dt = have > 0 ? L[table + (at_ >> 2)][at_ & 3] : 1.0 / 60.0;
        vec3 v = d * (sp * (1.0 / 128.0) * hist.w);
        vec3 acc = -sign(v) * k0.z * (v * v);
        acc.z -= k0.y;
        v += acc * dt;
        pos += v * dt;
        float l = length(v);
        sp = float(int(l * 128.0) & 0xffff);
        d = l > 0.0 ? trunc(v * (1.0 / l) * 127.0) : vec3(0.0);
    }
    if (since == 0) was = pos;
    ivec4 c8 = ivec4(a_col * 255.0 + 0.5);
    // between the two frames: on the way from the one to the other; and with its car by its share (MotionLive)
    pos = mix(was, pos, f) + mix(L[b + 30].xyz, L[b + 31].xyz, f) * (float(c8.z) * L[b + 33].x);
    vec4 p1 = vec4(pos, 1.0);
    vec4 cl = mat4(mix(L[b], L[b + 9], f), mix(L[b + 1], L[b + 10], f), mix(L[b + 2], L[b + 11], f), mix(L[b + 3], L[b + 12], f)) * p1;
    // eGetClipFlags, its depth alone: the game drops a particle whose middle is outside the view, and a wide sprite of smoke went out
    // all at once as its middle crossed the picture's edge. Here the picture's edge cuts it.
    if (!(abs(cl.z) <= abs(cl.w))) return;
    vec4 ahead = mix(L[b + 8], L[b + 17], f);
    float depth = dot(ahead, p1);
    mat4 screen = mat4(mix(L[b + 4], L[b + 13], f), mix(L[b + 5], L[b + 14], f), mix(L[b + 6], L[b + 15], f), mix(L[b + 7], L[b + 16], f));
    vec4 scr = screen * p1;
    if (scr.w == 0.0) return;
    vec3 at = scr.xyz / scr.w;
    if (!(abs(at.x) < 16384.0 && abs(at.y) < 16384.0)) return;
    float t = 1.0 - (life - age) * (1.0 / 1024.0) / k0.x;
    vec4 tt = vec4(t * t * t, t * t, t, 1.0);
    vec4 extra = mat4(L[b + 22], L[b + 23], L[b + 24], L[b + 25]) * tt;     // the size, the spin
    vec4 m0 = L[b + 26];            // H a step before and now, the most pixels, the far limit
    float pixels = extra.x > 0.0 ? extra.x * mix(m0.x, m0.y, f) / depth : 0.0;
    pixels = min(pixels, m0.z);
    if (!(pixels > 1.0) || !(depth < m0.w)) return;
    int angle = c8.x | (c8.y << 8);
    int delta = abs(extra.y) < 2.0e9 ? int(extra.y) & 0xffff : 0;
    int rot = ((angle & 1) != 0 ? angle - delta : angle + delta) & 0xffff;
    int corner = int(round(a_nrm.w * 127.0));
    vec2 e = vec2((corner & 1) != 0 ? pixels : -pixels, (corner & 2) != 0 ? pixels : -pixels);
    vec2 off;
    if (rot == 0) {
        off = e * vec2(0.5, 0.4375);
    } else {
        float th = float(rot) * L[b + 30].w, sn = sin(th), cs = sin(th + L[b + 31].w);
        off = vec2((cs * e.x - sn * e.y) * 0.5, (sn * e.x + cs * e.y) * 0.4375);
    }
    off.x *= k0.w;
    vec4 col = floor(clamp(mat4(L[b + 18], L[b + 19], L[b + 20], L[b + 21]) * tt, 0.0, 255.0));
    vec4 sheet = L[b + 29];         // the sheet's powers of two across and down, the depth's shift, TEX1's K
    int frame = c8.w, period = int(clock.z);
    if (period > 0) frame = (frame + int(life) / period - (int(life) - int(age)) / period) & int(clock.w);
    int pw = int(sheet.x), ph = int(sheet.y);
    vec2 cell = vec2(1.0 / float(1 << pw), 1.0 / float(1 << ph));
    v_st = (vec2(float(frame & ((1 << pw) - 1)), float((frame >> pw) & ((1 << ph) - 1))) + vec2(float(corner & 1), float((corner >> 1) & 1))) * cell;
    // the depth as the game cuts it: the bits of the float z, 28 of them, shifted
    float z = float(((floatBitsToInt(at.z) & 0x0fffffff) >> int(sheet.z)) & 0xffffff) / 16777216.0;
    gl_Position = clip * vec4(at.xy + off, z, 1.0);
    v_k = sheet.w / 16.0;
    v_far = gl_Position.z;
#ifdef CLIP_FAR
    gl_ClipDistance[0] = gl_Position.z;
#endif
    v_col = col / 255.0 * gl_Position.w;
    // The ball of smoke (2026-11-17). The screen's rows for Z and W go by the distance ahead alone, as any projection's do: each is
    // the row `ahead` times a number, plus a number. From them the fragment shader has the distance of what the picture already
    // shows behind this pixel, out of the depth buffer.
    vec3 size = abs(ahead.xyz);
    int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
    if (size[axis] > 1.0e-12 && clip[2][2] > 0.0) {
        vec4 row_z = vec4(screen[0].z, screen[1].z, screen[2].z, screen[3].z), row_w = vec4(screen[0].w, screen[1].w, screen[2].w, screen[3].w);
        float kz = row_z[axis] / ahead[axis], kw = row_w[axis] / ahead[axis];
        v_cam = vec4(kz, row_z.w - kz * ahead.w, kw, row_w.w - kw * ahead.w);
        float nearest = 4.0 * v_cam.z - v_cam.x;        // Z / W is 4 at the nearest the GS's depth holds
        v_cam2 = vec2(64.0 / clip[2][2], abs(nearest) > 1.0e-20 ? max((v_cam.y - 4.0 * v_cam.w) / nearest, 0.0) : 0.0);
        v_soft = vec4((corner & 1) != 0 ? 1.0 : -1.0, (corner & 2) != 0 ? 1.0 : -1.0, depth, 0.5 * pixels * depth / mix(m0.x, m0.y, f));
        // drawn as a ball (the renderer says so: SOFT_FRONT)
        if (vk_on(2, SOFT_FRONT)) {
            gl_Position.z = soft_front(v_cam, v_cam2.y, depth, v_soft.w, int(sheet.z), z, false) * clip[2][2] + clip[3][2];
            v_far = gl_Position.z;
#ifdef CLIP_FAR
            gl_ClipDistance[0] = gl_Position.z;
#endif
        }
    }
}

// v_sprite of a ball (above). The depth range: a point d metres ahead has Z / W = (x d + y) / (z d + w) and the buffer's value
// (Z / W - 2) / v_cam2.x; from the ball's back with a margin (1 % of the radius, 10^-4 of the distance, and 10^-5 of Z / W toward
// the far side for the rounding of the shader's own Z / W and division) to 10^6 m, where no pole of that comes between.
vec4 soft_sprite(vec4 cam, vec2 cam2, float middle, float w)
{
    vec4 r = vec4(smoothstep(0.15, 0.6, w), clamp((middle - cam2.y) / w, 0.0, 1.0), 1.0e30, -1.0e30);
    const float FAR = 1.0e6;
    float back = middle * 1.0001 + w * 1.01;
    float u1 = cam.z * back + cam.w, u2 = cam.z * FAR + cam.w;
    if (!(abs(u1) > 1.0e-20 && abs(u2) > 1.0e-20 && (u1 > 0.0) == (u2 > 0.0)) || cam2.x == 0.0) return r;
    float z1 = (cam.x * back + cam.y) / u1, z2 = (cam.x * FAR + cam.y) / u2;
    float m = 1.0e-5 * abs(z1);
    if (!(abs(z2 - z1) > 2.0 * m)) return r;
    z1 += z2 > z1 ? m : -m;
    float d1 = (z1 - 2.0) / cam2.x, d2 = (z2 - 2.0) / cam2.x;
    r.zw = vec2(min(d1, d2), max(d1, d2));
    return r;
}

void main()
{
#ifdef PULL
    {
        const int bits = (u.merged >> 8) & 31;
        const uint vi = uint(gl_VertexIndex);
        g_draw_i = gl_InstanceIndex + int(vi >> uint(bits));
        const uint at = (vi & ((1u << uint(bits)) - 1u)) * 8u;     // NativeVertex: 32 bytes
        a_pos = vec3(uintBitsToFloat(V[at]), uintBitsToFloat(V[at + 1u]), uintBitsToFloat(V[at + 2u]));
        const uint c = V[at + 3u], n = V[at + 6u];
        a_col = vec4(un8(c & 255u), un8(c >> 8 & 255u), un8(c >> 16 & 255u), un8(c >> 24));
        a_st = vec2(uintBitsToFloat(V[at + 4u]), uintBitsToFloat(V[at + 5u]));
        a_nrm = vec4(sn8(n & 255u), sn8(n >> 8 & 255u), sn8(n >> 16 & 255u), sn8(n >> 24));
        a_w = uintBitsToFloat(V[at + 7u]);
        a_pos_mid = a_pos;
        a_mid_r = a_w;
        a_col_mid = a_col;
        a_st_mid = a_st;
    }
#endif
    v_sheet_st = vec2(0.0);
    v_sheet_w = 0.0;
#ifdef BINDLESS
    v_st2 = vec2(0.0);
    v_col2 = vec4(0.0);
    bool op_sphere = V_KIND >= 0 ? (V_KIND & 256) != 0 : (u.flags & ONEPASS) != 0 && (floatBitsToInt(u.lod_l) & 0x20000000) != 0;
#else
    bool op_sphere = false;
#endif
    vec4 col2 = vec4(0.0);
    mat4 clip = u.clip;
    int light = u.light;
    int flags = u.flags;
#if defined(BINDLESS) || defined(TEXWIN)
    if ((u.merged & 2) != 0) {
        v_tex = ivec2(D[DRAW_I].tex, (u.tex_mode & ~0x01ff7f00) | D[DRAW_I].tex_hi);
        v_lod = exp2(D[DRAW_I].lod_l);
    } else {
        v_tex = ivec2(u.bits16 >> 1, u.tex_mode);
        v_lod = exp2(u.lod_l);
    }
    // (C4c, 2026-12-17: v_lod is 2^L, the level's scale, worked out once a vertex, not in every pixel; native.frag's LOD_S)
#endif
    if (u.merged != 0) {
        clip = D[DRAW_I].clip;
        if (D[DRAW_I].mid == 2) clip = camera_times(u.clip, clip);
        // 3 (2026-12-11 23:45, stage 4's end): an object of the card's that moves, clip its local-world matrix and clip_mid that halfway
        // to the frame before's: the picture's of them, then its view's camera in this picture
        else if (D[DRAW_I].mid == 3) clip = camera_times(u.clip, picture_mix(D[DRAW_I].clip_mid, clip));
        else if (D[DRAW_I].mid != 0) clip = picture_mix(D[DRAW_I].clip_mid, clip);
        light = D[DRAW_I].light;
        // The working build (2026-12-02, the user's "Доведи склейку вызовов"): the game's own bits of the draw (vi07: light, road,
        // sphere map, gloss) are each draw's, so draws lit otherwise go out in one run; the port's bits above stay the run's
        flags = (u.flags & ~0xffff) | (D[DRAW_I].flags & 0xffff);
    }
    if (vk_on(1, PARTICLE)) {
        particle(clip, light * QUADS);
        return;
    }
    // a picture between two frames: the vertex on the line through its place halfway and its own (exactly those at the half and at 1)
    float f = picture_f();
    vec3 place = f < 1.0 ? mix(a_pos_mid, a_pos, 2.0 * f - 1.0) : a_pos;
    // MID_W: the clip space's line through the halfway place and the frame's, the distance at this picture's point of it over the
    // halfway one (`den`); none ahead of the camera there: the sprite is behind it at this picture's time, not drawn
    bool behind = false;
    if (f < 1.0 && vk_on(32, MID_W)) {
        float t = 2.0 * f - 1.0, den = 1.0 + t * (a_mid_r - 1.0);
        if (den > 1.0e-4) place = (a_pos_mid + t * (a_mid_r * a_pos - a_pos_mid)) / den;
        else behind = true;
    }
    v_soft = vec4(0.0);
    v_cam = vec4(0.0);
    v_cam2 = vec2(0.0);
    v_rect = vec4(0.0);
    v_sprite = vec4(-1.0);
    v_qone = 0.0;
    if (vk_on(8, RECT)) {
        ivec3 b = ivec3(round(a_nrm.xyz * 127.0));
        int at = b.x + (b.y << 7) + (b.z << 14);
        if (at > 0) v_rect = L[at - 1];
    }
    bool soft2d = vk_on(4, SOFT_2D) && light >= 0;
    bool drop = false;
    // the port's sprite's depth may come uncut (native.cpp, g_soft_fine): cut to the bit as the GS cuts it for a sprite drawn flat
    float zfine = place.z;
    if (soft2d && !vk_on(2, SOFT_FRONT)) place.z = floor(place.z * 16777216.0) / 16777216.0;
    gl_Position = clip * vec4(place, 1.0) * (soft2d ? 1.0 : a_w);
    // The game's own particle as a ball of smoke: how far its middle is comes out of the sprite's own depth, by the view's numbers
    if (soft2d && clip[2][2] > 0.0) {
        vec4 cam = L[light * QUADS], more = L[light * QUADS + 1];      // more: the nearest distance, 2 ^ (shift + 2), the shift
        float zw = 2.0 + zfine * more.y;
        float under = zw * cam.z - cam.x;
        float middle = abs(under) > 1.0e-20 ? (cam.y - zw * cam.w) / under : 0.0;
        if (middle > 0.0 && a_w > 0.0) {
            v_cam = cam;
            v_cam2 = vec2(64.0 / clip[2][2], more.x);
            v_soft = vec4(a_nrm.xy, middle, a_w);
            v_sprite = soft_sprite(cam, v_cam2, middle, a_w);
            v_qone = clip[0][3] == 0.0 && clip[1][3] == 0.0 && clip[2][3] == 0.0 && clip[3][3] == 1.0 ? 1.0 : 0.0;
            if (vk_on(2, SOFT_FRONT)) gl_Position.z = soft_front(cam, more.x, middle, a_w, int(more.z), zfine, more.w != 0.0) * clip[2][2] + clip[3][2];
            // Optimized: the same test as soft_none's second half, on numbers each corner of the sprite has the same (its z and radius
            // are the sprite's), so all four corners go together and the quad is left with no area
            drop = vk_on(16, SOFT_DROP) && a_w >= 0.61 && middle <= more.x;
        }
    }
    // VU1 adds X / W to 2^19 as a float, which leaves four bits of fraction (the old path's floats round to the nearest)
    if (u.snap.x > 0.0 && gl_Position.w > 0.0) {
        vec2 px = (gl_Position.xy / gl_Position.w + 1.0) * u.snap;
        px = floor(px * 16.0 + 0.5) / 16.0;
        gl_Position.xy = (px / u.snap - 1.0) * gl_Position.w;
    }
    v_k = soft2d ? 0.0 : a_nrm.w * 127.0 / 16.0;      // (a soft sprite's K 0: its byte carried 2Opt's sun till 2026-12-10)
    v_far = gl_Position.z;
#ifdef CLIP_FAR
    gl_ClipDistance[0] = gl_Position.z;     // past the far plane, as the fragment shader's discard did: clipped before the rasterizer
#endif
    vec4 col = a_col * 255.0;
    // MID_W: the colour by the picture's time, halfway's to the frame's (2026-12-10: a puff fades between the game's frames too;
    // before halfway on past it, as the emitter's curve goes on)
    if (f < 1.0 && vk_on(32, MID_W)) col = clamp(mix(a_col_mid, a_col, 2.0 * f - 1.0), 0.0, 1.0) * 255.0;
    vec2 scroll = u.scroll;
    if (f < 1.0 && u.merged != 0 && !vk_pass2()) scroll -= (1.0 - f) * vec2(D[DRAW_I].scroll_ds, D[DRAW_I].scroll_dt);
    vec2 st = a_st + scroll;
    if (light >= 0 && (flags & 0x1c0) != 0) {
        int b = light * QUADS;
        vec4 m0 = L[b + MAT], diffuse = L[b + MAT + 1], specular = L[b + MAT + 2], gloss = L[b + MAT + 3];
        // vuiCalculateReflectionVectorsAndDecompressNormals: the length is VU1's fast inverse root, not an exact one
        vec3 n = a_nrm.xyz, v = a_pos - L[b + EYE].xyz;
        vec3 r = v - n * (2.0 * dot(v, n));
        r *= fast_pow(dot(r, r), root.x, root.y);
        vec3 ld = L[b + DIR].xyz * n.x + L[b + DIR + 1].xyz * n.y + L[b + DIR + 2].xyz * n.z;
        vec3 ls = L[b + DIR].xyz * r.x + L[b + DIR + 1].xyz * r.y + L[b + DIR + 2].xyz * r.z;
        bool has_gloss = (flags & 4) != 0;
        vec2 power = has_gloss ? gloss.xy : m0.xy;
        vec3 s = max(ls, vec3(m0.z));
        s = vec3(fast_pow(s.x, power.x, power.y), fast_pow(s.y, power.x, power.y), fast_pow(s.z, power.x, power.y));
        vec3 lit = vec3(col.rgb);
        if ((flags & 0x80) != 0) {
            // vuiReferenceLighter; ftoi0 leaves whole numbers
            vec3 d = max(ld, vec3(0.0));
            vec3 c = L[b + COLOUR + 3].xyz;
            float a = L[b + COLOUR + 3].w;
            for (int i = 0; i < 3; i++) {
                c += L[b + COLOUR + i].xyz * diffuse.xyz * d[i] + L[b + COLOUR + i].xyz * specular.xyz * s[i];
                a += L[b + COLOUR + i].w * d[i];
            }
            vec3 mix_ = 1.0 + (col.rgb - 255.0) * m0.w;
            lit = floor(clamp(c * mix_, 0.0, 255.0));
            col = vec4(lit, floor(clamp(has_gloss ? gloss.z + gloss.w * s.x : a, 0.0, 255.0)));
        }
        // vuiReferenceRoadSpecularBasePass: the frame's alpha for the second pass
        if ((flags & 0x40) != 0) {
            vec3 sr = max(ls, vec3(m0.z));
            col.a = floor(clamp(gloss.z + gloss.w * fast_pow(sr.x, gloss.x, gloss.y), 0.0, 255.0));
        }
        if (vk_pass2() || op_sphere) {
            // vuiSphericalEnvMapper: x and z of the matrix negated. RGBAQ takes the low byte of the alpha, whatever it came to
            // (stage B: the same for the first pass that has the sphere map in it, into its own outputs)
            vec3 e0 = L[b + ENV].xyz * vec3(-1, 1, -1), e1 = L[b + ENV + 1].xyz * vec3(-1, 1, -1), e2 = L[b + ENV + 2].xyz * vec3(-1, 1, -1);
            vec3 q = e0 * r.x + e1 * r.y + e2 * r.z;
            vec3 h = q + vec3(0.0, 0.0, 1.0);
            vec2 st_e = q.xy * fast_pow(dot(h, h), root.x, root.y) * 0.5 + 0.5;
            vec4 col_e = vec4(has_gloss ? lit : vec3(128.0), float(int(diffuse.w + specular.w * q.z) & 255));
            if (vk_pass2()) {
                st = st_e;
                col = col_e;
            } else {
#ifdef BINDLESS
                v_st2 = st_e;
#endif
                col2 = col_e;
            }
        }
    }
    v_col = col / 255.0 * gl_Position.w;
#ifdef BINDLESS
    if (op_sphere) v_col2 = col2 / 255.0 * gl_Position.w;
#endif
    v_st = st;
    // SHEET: a particle whose cell of the sheet is another than the frame before's, its cell then laid over the frame's by how far
    // back the picture is (1 - f: the whole of it at the frame before, none at the frame's own picture)
    if (f < 1.0 && vk_on(64, SHEET) && a_st_mid != a_st) {
        v_sheet_st = a_st_mid + u.scroll;
        v_sheet_w = 1.0 - f;
    }
    if (drop || behind) gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);     // outside the view: the rasterizer drops the quad, no pixel is shaded
}
