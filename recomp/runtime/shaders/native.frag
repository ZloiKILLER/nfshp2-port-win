#version 450
#ifdef BINDLESS
#extension GL_EXT_nonuniform_qualifier : require
#endif
// TFX MODULATE on the GS's bytes: (Cv * Ct) >> 7, so 0x80 is 1.0 and a vertex of 248 nearly doubles the texel.
// With the texture off the colour is the vertex's.
layout(push_constant) uniform Push {
    mat4 clip;
    vec2 scroll;
    float alpha_test;
    float blend_alpha;
    float textured;
    int light;
    int flags;
    int pass;
    int tfx;
    float lod_l;
    int bits16;         // bit 0: the target is PSMCT16 (the envmap views); above it the texture's place in the array (BINDLESS)
    int tex_mode;       // bits: 1 repeat s, 2 repeat t, 4 mag linear, 8 min linear, 16 mip linear, 32 the GPU's filter; from bit 8 the last level;
                        // 0x1000000 the size in bits 16-23 (tex_size); 0x2000000 the GS's sampling by the card's sampler (sample_card)
} u;
#ifdef BINDLESS
// Every texture in one array (native_vk.cpp, "the textures in one array", 2026-12-03, the user's "Делай 2 3 4"): the draw's own
// is native.vert's v_tex.x, so the draws of a run (one call) can each have another. A run's draws are each their own draw of
// the call (separate invocation groups), so the index is dynamically uniform as Vulkan has it. tex_mode and lod_l come the same
// way, as a run's draws differ in them too (the size and the levels: the texture's); the same numbers as the push constants'.
layout(set = 3, binding = 0) uniform sampler2D texs[];
// the same images with their samplers without the anisotropy (native_vk.cpp, kTexOwnAf: card_tex, the own anisotropic filter)
layout(set = 3, binding = 1) uniform sampler2D texs_iso[];
layout(location = 10) flat in ivec2 v_tex;
layout(location = 11) flat in float v_lod;
#define tex texs[v_tex.x]
#define TEX_MODE v_tex.y
#define LOD_S v_lod              // 2^L (native.vert)
#elif defined(TEXWIN)
// D3D11's window of 16 textures (native_vk.cpp, "the window of textures", 2026-12-03, the user's "Делай окно 16"): D3D11 at
// feature level 11_0 has no array indexed by a number the shader works out, so a run's textures are 16 slots (t32-t47 with
// samplers s0-s15, tools/recomp/spv2d3d.py) and the draw's own (v_tex.x, as BINDLESS's place) is taken by a switch over them,
// each case with a fixed slot. The number is the draw's: the switch takes one way in all of a draw's pixels, so the four pixels
// of a quad (one triangle's, one draw's) are in one case and texture() keeps its own derivatives in it. (2026-12-03, the user's
// "Делай 1 и 2": it was textureGrad with the derivatives taken before the switch, fxc's sample_d, which Intel's guide puts at a
// quarter of the sampler's rate; the plain sample is what Vulkan's texture() is, fxc takes it in the switch.)
// Each place is an array (the textures by size, native_vk.cpp's pages; a texture outside them an array of its one layer, the
// D3D11 layer's arr_srv): v_tex.x is the place in its low 4 bits and the layer above them.
layout(set = 3, binding = 0) uniform sampler2DArray texw[16];
layout(location = 10) flat in ivec2 v_tex;
layout(location = 11) flat in float v_lod;
#define TEX_MODE v_tex.y
#define LOD_S v_lod              // 2^L (native.vert)
#define W_LAYER float(v_tex.x >> 4)
#define W_SWITCH(X) switch (v_tex.x & 15) { case 0: X(0) case 1: X(1) case 2: X(2) case 3: X(3) case 4: X(4) case 5: X(5) case 6: X(6)     case 7: X(7) case 8: X(8) case 9: X(9) case 10: X(10) case 11: X(11) case 12: X(12) case 13: X(13) case 14: X(14) default: X(15) }
ivec2 w_size(int level)
{
#define X(i) return textureSize(texw[i], level).xy;
    W_SWITCH(X)
#undef X
}
vec4 w_fetch(ivec2 at, int level)
{
#define X(i) return texelFetch(texw[i], ivec3(at, v_tex.x >> 4), level);
    W_SWITCH(X)
#undef X
}
vec4 w_lod(vec2 uv, float l)
{
#define X(i) return textureLod(texw[i], vec3(uv, W_LAYER), l);
    W_SWITCH(X)
#undef X
}
vec4 w_tex(vec2 uv)
{
#define X(i) return texture(texw[i], vec3(uv, W_LAYER));
    W_SWITCH(X)
#undef X
}
#define T_SIZE(l) w_size(l)
#define T_FETCH(at, l) w_fetch(at, l)
#define T_LOD(uv, l) w_lod(uv, l)
#define T_TEX(uv) w_tex(uv)
#else
layout(set = 0, binding = 0) uniform sampler2D tex;
#define TEX_MODE u.tex_mode
#define LOD_S exp2(u.lod_l)
#endif
#ifndef TEXWIN
// the texture's reads (TEXWIN: by the window's switch)
#define T_SIZE(l) textureSize(tex, l)
#define T_FETCH(at, l) texelFetch(tex, at, l)
#define T_LOD(uv, l) textureLod(tex, uv, l)
#define T_TEX(uv) texture(tex, uv)
#endif
// false for the pipelines of draws without the alpha test: a shader with no discard in it keeps the GPU's early depth test
layout(constant_id = 0) const bool ALPHA_TEST = true;
// The draw's way of drawing as constants (2026-12-02, the user's "step 1"). One shader for every way the GS draws had all of them
// as branches on the push constants at every pixel: on Intel's UHD 630 a layer of the picture cost 1.88 ms with the texels
// nearest and 3.88 ms with them linear, where the card's own filter takes 0.34 ms (work/gpubench: 1980 instructions, 49 sends).
// A variant of the pipeline has these set (native_vk.cpp, variant_spec) and the compiler takes out what that draw does not do:
// 1.01 and 2.87 ms, the same bytes to the pixel (work/gpubench/verify). -1, as the pipelines are made: read from the push
// constants, as before. The mirror's glass (128) and SOFT have none; the card's filter (32) has, a byte off in a rare pixel
// (native_vk.cpp, variant_of).
layout(constant_id = 1) const int S_TEXTURED = -1;     // 0, 1
layout(constant_id = 2) const int S_PASS = -1;         // u.pass
layout(constant_id = 3) const int S_TFX = -1;          // u.tfx
layout(constant_id = 4) const int S_TEXBITS = -1;      // u.tex_mode & 0x120080ff: the ways of sampling (the last level, the size and AF's most stay pushed)
layout(constant_id = 5) const int S_BITS16 = -1;       // u.bits16 != 0
layout(constant_id = 6) const int S_BLEND = -1;        // the kind of u.blend_alpha: k_blend
layout(constant_id = 7) const int S_ATEST = -1;        // u.alpha_test > 0.5
layout(constant_id = 8) const int S_DEBUG = -1;        // (u.flags >> 20) & 3: HP2_SHADOWDEBUG's two kinds; 4: SHEET (u.flags 0x10000000)
bool k_textured() { return S_TEXTURED >= 0 ? S_TEXTURED != 0 : u.textured > 0.5; }
int k_pass() { return S_PASS >= 0 ? S_PASS : u.pass; }
int k_tfx() { return S_TFX >= 0 ? S_TFX : u.tfx; }
bool k_tm(int bit) { return S_TEXBITS >= 0 ? (S_TEXBITS & bit) != 0 : (TEX_MODE & bit) != 0; }
bool k_bits16() { return S_BITS16 >= 0 ? S_BITS16 != 0 : (u.bits16 & 1) != 0; }
// 0: below -3.5, 1: below -2.5, 2: below -1.5, 3: below 0 (the texel's alpha), 4: the factor itself
int k_blend()
{
    return S_BLEND >= 0 ? S_BLEND : u.blend_alpha < -3.5 ? 0 : u.blend_alpha < -2.5 ? 1 : u.blend_alpha < -1.5 ? 2 : u.blend_alpha < 0.0 ? 3 : 4;
}
bool k_atest() { return S_ATEST >= 0 ? S_ATEST != 0 : u.alpha_test > 0.5; }
bool k_debug(int bit) { return S_DEBUG >= 0 ? ((S_DEBUG << 20) & bit) != 0 : (u.flags & bit) != 0; }
// C4b (2026-12-17): the sheet's second read only in the variants of draws with SHEET (native.vert sets v_sheet_w only there)
bool k_sheet() { return S_DEBUG >= 0 ? (S_DEBUG & 4) != 0 : (u.flags & 0x10000000) != 0; }
// The texture's size at a level: from the push constants where native_vk.cpp knows it (bit 24, a power of two each way: log2 of
// the width in bits 16-19, of the height in 20-23), as Vulkan has a level's, else asked of the image (a send each time).
ivec2 tex_size(int level)
{
    if ((TEX_MODE & 0x1000000) != 0) return max(ivec2(1 << ((TEX_MODE >> 16) & 15), 1 << ((TEX_MODE >> 20) & 15)) >> level, ivec2(1));
    return T_SIZE(level);
}
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_st;
layout(location = 2) in float v_k;
layout(location = 3) in float v_far;
// a glyph's own rectangle of the texture, s0 t0 s1 t1 (native.vert; native.cpp, rect_quads); z <= x: none
layout(location = 7) flat in vec4 v_rect;
// SHEET (native.vert): a particle's cell of the sheet a frame before, and how much of it goes over the frame's (0: none)
layout(location = 12) in vec2 v_sheet_st;
layout(location = 13) flat in float v_sheet_w;
// where the texture is read: v_st, or the frame before's cell (main, SHEET)
vec2 g_st;
layout(location = 0) out vec4 o_col;
#ifdef SOFT
// Particles: High, the soft sprite (2026-11-17). A sprite is a flat sheet at the depth of its middle, and the road cut a large
// puff of smoke along a hard line. Here the particle is a ball of its own radius about that middle: a pixel shows as much of it
// as the share of the ball's thickness there that lies in front of what the picture already has behind it (a copy of the depth
// made before the frame's first such sprite: native_vk.cpp, copy_depth_soft). So a puff sinks into the ground and goes round a
// car, and thins out as the camera comes into it, where the game's goes out at once. Small ones (sparks, stones) stay as they are.
layout(set = 2, binding = 0) uniform sampler2D scene_depth;
#ifndef SOFT_SCALE
// The working build (2026-12-02, the user's word "1 on every Advanced"): the depth test before the shader. A soft sprite writes no
// depth (native_vk.cpp, the soft pipelines), so testing before or after gives the same picture to the bit; the discards below (the
// far plane, the alpha test) only drop what was to be drawn. With them in the shader the card may run it for every pixel of the
// sprite, those behind a car, the road or a wall too, and test after. (At 1 / 2 and 1 / 4 there is no depth to test: SOFT_ZTEST
// does it in the shader, and its early out comes before the texture.)
layout(early_fragment_tests) in;
#endif
layout(location = 4) in vec4 v_soft;        // native.vert: where in the sprite, how far its middle is, its radius
layout(location = 5) flat in vec4 v_cam;
layout(location = 6) flat in vec2 v_cam2;
layout(location = 8) flat in vec4 v_sprite;    // native.vert: what soft_share has the same over the sprite (x < 0: none)
layout(location = 9) flat in float v_qone;      // native.vert: 1 - the draw's W is 1 everywhere, log2(1 / Q) is 0

// the working build's Optimized (work/smoke, 2026-12-02): SOFT_SCALE 2 or 4, the sprite drawn into the smoke's own image at
// that part of the picture each way (native_vk.cpp, g.smoke): the picture's depth (the copy) read at the middle of the pixels a
// pixel here stands for; SOFT_ZTEST, the depth test the picture's pass would do, made here against the copy at four of them.
#ifdef SOFT_SCALE
ivec2 soft_at() { return ivec2(gl_FragCoord.xy) * SOFT_SCALE + SOFT_SCALE / 2; }
#ifdef SOFT_ZTEST
float soft_ztest()
{
    ivec2 b = ivec2(gl_FragCoord.xy) * SOFT_SCALE;
    const int lo = SOFT_SCALE / 4, hi = SOFT_SCALE * 3 / 4;
    float z = clamp(gl_FragCoord.z, 0.0, 1.0);     // the depth clamp's
    float n = (z >= texelFetch(scene_depth, b + ivec2(lo, lo), 0).r ? 1.0 : 0.0) + (z >= texelFetch(scene_depth, b + ivec2(hi, lo), 0).r ? 1.0 : 0.0) +
              (z >= texelFetch(scene_depth, b + ivec2(lo, hi), 0).r ? 1.0 : 0.0) + (z >= texelFetch(scene_depth, b + ivec2(hi, hi), 0).r ? 1.0 : 0.0);
    return n * 0.25;                // Z24 on the GS: larger is nearer (GREATER_OR_EQUAL)
}
#endif
#else
ivec2 soft_at() { return ivec2(gl_FragCoord.xy); }
#endif

float soft_share()
{
    // (the working build, 2026-12-02: a ball of 0.15 or less is 1 to the bit as well: its weight in the mix at the end is 0, and
    // 1 + 0 x (share - 1) is 1 - so neither the depth nor the rest for it. work/gpubench/verify -1, VERIFY_SAME: 0 of 600 sets off
    // on the UHD 630; on the smoke stand's large balls the same time, 23.3 ms to 23.5 - what it saves is the small ones' fetch)
    if (!(v_soft.w > 0.15)) return 1.0;
    float out2 = dot(v_soft.xy, v_soft.xy);
    float share;
    if (v_sprite.x >= 0.0) {
        // The working build (2026-12-02, "Расчёты на спрайт"): the sprite's own numbers from native.vert, the same to the bit. A
        // ball wholly nearer than the nearest the view shows: its share is 0 whatever lies behind it (0 times a clamped part), so
        // no depth; what lies past its back (the depth in v_sprite.zw): that part is 1, so no division.
        if (v_sprite.y == 0.0) {
            share = 0.0;
        } else {
            float d = texelFetch(scene_depth, soft_at(), 0).r;
            if (d >= v_sprite.z && d <= v_sprite.w) {
                share = v_sprite.y;
            } else {
                float zw = 2.0 + d * v_cam2.x;
                float under = zw * v_cam.z - v_cam.x;
                float behind = abs(under) > 1.0e-20 ? (v_cam.y - zw * v_cam.w) / under : 1.0e9;
                if (!(behind > 0.0)) behind = 1.0e9;    // nothing there
                float half_thick = v_soft.w * sqrt(max(1.0 - out2, 0.0625));
                share = clamp((behind - (v_soft.z - half_thick)) / (2.0 * half_thick), 0.0, 1.0) * v_sprite.y;
            }
        }
        share *= 1.0 - smoothstep(0.7, 1.0, sqrt(out2));
        return mix(1.0, share, v_sprite.x);
    }
    float zw = 2.0 + texelFetch(scene_depth, soft_at(), 0).r * v_cam2.x;
    float under = zw * v_cam.z - v_cam.x;
    float behind = abs(under) > 1.0e-20 ? (v_cam.y - zw * v_cam.w) / under : 1.0e9;
    if (!(behind > 0.0)) behind = 1.0e9;    // nothing there
    float half_thick = v_soft.w * sqrt(max(1.0 - out2, 0.0625));
    share = clamp((behind - (v_soft.z - half_thick)) / (2.0 * half_thick), 0.0, 1.0);
    share *= clamp((v_soft.z - v_cam2.y) / v_soft.w, 0.0, 1.0);
    // A ball has no corners: nothing of it past the circle within the sprite. A large puff near the camera showed the straight
    // edge of its sprite (the user's picture, 2026-11-17: a dark cloud ending at an upright line): its cell of the sheet, 32
    // texels stretched over hundreds of pixels, is not clear at its border, and the next cell's texels come into the filter there.
    share *= 1.0 - smoothstep(0.7, 1.0, sqrt(out2));
    return mix(1.0, share, smoothstep(0.15, 0.6, v_soft.w));
}
// A large ball's sprite past its circle (2026-12-02, the smoke's cost on the UHD 630): soft_share is 0 there to the bit (both
// smoothsteps at 1, with a margin: 0.61 and 1.001), so the pixel comes out (0, 0, 0, 0) whatever its texel, and main gives that
// without the texture and the depth. Not a discard: the blend still writes that 0 into the frame's alpha, as it did.
// The working build (2026-12-02, the user's "3 on every Advanced"): also a ball whose middle is no further than the nearest the
// view shows (the camera inside the smoke): soft_share's factor for that, clamp((z - nearest) / radius, 0, 1), is 0 to the bit
// there, so the share is 0 and the pixel (0, 0, 0, 0) as well. Still written, not left out: the frame's alpha takes that 0, as it did.
bool soft_none()
{
    return v_soft.w >= 0.61 && (sqrt(dot(v_soft.xy, v_soft.xy)) >= 1.001 || v_soft.z <= v_cam2.y);
}
#endif

// The GS's sampling, integers and all: the same bytes as the software GS's sample_level and sample_tex.
ivec4 texel(int level, ivec2 at, ivec2 size)
{
    if (k_tm(1)) at.x &= size.x - 1; else at.x = clamp(at.x, 0, size.x - 1);
    if (k_tm(2)) at.y &= size.y - 1; else at.y = clamp(at.y, 0, size.y - 1);
    ivec4 t = ivec4(T_FETCH(at, level) * 255.0 + 0.5);
    if (k_pass() == 2 && !k_tm(64)) t.rgb = t.rgb / 8 * 8;     // the sphere map keeps 5 bits; CARSELECTENVMAP its own
    return t;
}

ivec4 sample_level(int level, vec2 uv, bool linear)
{
    ivec2 size = tex_size(level);
    uv /= float(1 << level);
    if (!linear) return texel(level, ivec2(floor(uv)), size);
    uv -= 0.5;
    vec2 f = floor(uv);
    ivec2 i = ivec2(f), w = ivec2((uv - f) * 256.0);
    ivec4 t00 = texel(level, i, size), t10 = texel(level, i + ivec2(1, 0), size);
    ivec4 t01 = texel(level, i + ivec2(0, 1), size), t11 = texel(level, i + ivec2(1, 1), size);
    ivec4 top = t00 + ((t10 - t00) * w.x >> 8), bottom = t01 + ((t11 - t01) * w.x >> 8);
    return top + ((bottom - top) * w.y >> 8);
}

// The rear-view mirror's picture on a car's own mirror glass (tex_mode 128; native.cpp, mirror_glass_now; the user, 2026-11-24).
// v_st.x is the place across the glass, -1 to 1 toward the car's left, v_st.y the picture's own t. The vertices' colour is no
// colour (the draw is DECAL) but the glass's numbers, the same at all its vertices: r the side (0 the right mirror, 255 the
// left, 128 the one inside), g the width of the picture's part over the glass, b its middle, both in 255ths of the picture.
//  - A side mirror is aspheric: flat over its inner two thirds, and over the outer third the picture runs on faster, by the
//    square of the way into that third (GLASS_CURVE; native.cpp's kGlassCurve is the same number, for the part's reach).
//  - The picture is taken at a quarter of its resolution: what a copy a quarter the size, each texel the mean of 4 x 4, would
//    give under a linear filter. A tap of the linear sampler at the corner four texels share is their mean; four such taps
//    are a quarter-size texel, and four of those are mixed as the copy's texels would be.
//  - The working build's Reflections: Optimized (2026-12-02, the user's word): at an eighth (the vertices' a 64), each texel
//    the mean of 8 x 8, sixteen taps. At a quarter the sums go in the same order as before, so the same to the bit.
const float GLASS_CURVE = 1.0;
vec4 sample_glass(vec4 c)
{
    float side = c.r > 191.0 ? 1.0 : c.r < 64.0 ? -1.0 : 0.0;
    float across = v_st.x, outer = across * side - 1.0 / 3.0;
    if (outer > 0.0) across += side * GLASS_CURVE * outer * outer;
    vec2 uv = vec2(c.b / 255.0 + across * (c.g / 255.0) * 0.5, v_st.y);
    vec2 size = vec2(tex_size(0));
    if (c.a < 96.0) {                   // at an eighth
        vec2 at = uv * size * 0.125 - 0.5;
        vec2 f = floor(at), w = at - f;
        vec4 sum = vec4(0.0);
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 2; i++) {
                vec2 base = (f + vec2(float(i), float(j))) * 8.0;
                vec4 t = vec4(0.0);
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++) t += T_LOD((base + vec2(float(2 * x + 1), float(2 * y + 1))) / size, 0.0);
                sum += t * 0.0625 * (i == 0 ? 1.0 - w.x : w.x) * (j == 0 ? 1.0 - w.y : w.y);
            }
        return sum * 255.0;
    }
    vec2 at = uv * size * 0.25 - 0.5;
    vec2 f = floor(at), w = at - f;
    vec4 sum = vec4(0.0);
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            vec2 base = (f + vec2(float(i), float(j))) * 4.0;
            vec4 t = T_LOD((base + vec2(1.0, 1.0)) / size, 0.0) + T_LOD((base + vec2(3.0, 1.0)) / size, 0.0) +
                     T_LOD((base + vec2(1.0, 3.0)) / size, 0.0) + T_LOD((base + vec2(3.0, 3.0)) / size, 0.0);
            sum += t * 0.25 * (i == 0 ? 1.0 - w.x : w.x) * (j == 0 ? 1.0 - w.y : w.y);
        }
    return sum * 255.0;
}

// The menus' grid (tex_mode 0x8000; native.cpp, the car select screen's GRID, the pilot of wide menus, 2026-11-27). The texture is
// 512 x 384 texels of squares, its lines straight but not evenly spaced (the steps go from 12.9 to 16.1 texels) nor of one
// thickness (1.4 to 2.8 texels), the upright ones lighter than the ones across. The user, 2026-11-27: "it must repeat it one to
// one, only wider, and a little less sharp". So the lines are the texture's own: every line's middle and thickness as measured
// from it (work/nshots/menugrid: the centroid of its alpha over every row or column clear of the other lines, which the lines
// keep to within 0.02 texel; its thickness the alpha's sum over the full alpha), in texels with a texel's middle at .5. Past the
// texture's edge the same lines come again, the copy put on so that the step across the join is the mean step (14.3776 across,
// 14.3636 down): the texture's own edges do not meet (6.1 texels from the left edge to the first line, 2.7 from the last to the
// right edge), and laid end to end it would show a narrow cell. Worked out per pixel rather than read, so a line is as sharp as
// the screen, with an edge of GRID_SOFT pixels; its colour fades to the gaps' grey with the cover, as the texture's own edge
// texels do. The colours are the texture's: an upright line's middle (20, 94), a line across (10, 4), a gap (149, 94).
const float GRID_X[36] = float[](
    6.106, 20.660, 35.000, 49.340, 63.894, 78.047, 94.106, 108.660, 122.106, 136.660, 151.000, 165.340,
    180.661, 195.000, 207.894, 222.047, 236.660, 251.000, 265.340, 279.953, 294.106, 308.660, 323.000, 337.340,
    351.894, 366.047, 381.340, 395.953, 409.340, 423.953, 438.106, 452.660, 467.000, 481.340, 495.000, 509.340);
const float GRID_XW[36] = float[](
    1.677, 1.920, 1.788, 1.920, 1.677, 1.912, 1.677, 1.920, 1.677, 1.920, 1.788, 1.920,
    1.894, 1.968, 1.677, 1.912, 1.892, 1.968, 1.891, 1.912, 1.677, 1.920, 1.788, 1.920,
    1.677, 1.912, 1.891, 1.912, 1.891, 1.912, 1.677, 1.920, 1.788, 1.920, 1.380, 1.920);
const float GRID_Y[27] = float[](
    3.655, 18.139, 30.125, 44.500, 58.875, 73.263, 87.655, 102.095, 116.500, 130.905, 145.345, 159.737,
    174.125, 188.500, 202.875, 217.263, 231.655, 246.095, 260.500, 274.905, 289.345, 303.737, 318.125, 332.500,
    346.875, 361.263, 375.655);
const float GRID_YW[27] = float[](
    2.638, 1.527, 2.543, 2.257, 2.543, 2.206, 2.638, 2.297, 2.763, 2.297, 2.638, 2.206,
    2.543, 2.257, 2.543, 2.206, 2.638, 2.297, 2.763, 2.297, 2.638, 2.206, 2.543, 2.257,
    2.543, 2.206, 2.638);
const float GRID_STEP_X = 14.3776, GRID_STEP_Y = 14.3636;
const float GRID_SOFT = 1.75;
float grid_cover_x(float u, float w)
{
    float period = GRID_X[35] + GRID_STEP_X - GRID_X[0];
    float start = GRID_X[0] - GRID_STEP_X * 0.5;
    float local = u - floor((u - start) / period) * period;
    int i = int(floor((local - GRID_X[0]) / GRID_STEP_X + 0.5));
    float best = 0.0;
    for (int j = i - 1; j <= i + 1; j++) {
        int k = j < 0 ? j + 36 : j > 35 ? j - 36 : j;
        float c = GRID_X[k] + (j < 0 ? -period : j > 35 ? period : 0.0);
        best = max(best, clamp((GRID_XW[k] * 0.5 - abs(local - c)) / w + 0.5, 0.0, 1.0));
    }
    return best;
}
float grid_cover_y(float v, float w)
{
    float period = GRID_Y[26] + GRID_STEP_Y - GRID_Y[0];
    float start = GRID_Y[0] - GRID_STEP_Y * 0.5;
    float local = v - floor((v - start) / period) * period;
    int i = int(floor((local - GRID_Y[0]) / GRID_STEP_Y + 0.5));
    float best = 0.0;
    for (int j = i - 1; j <= i + 1; j++) {
        int k = j < 0 ? j + 27 : j > 26 ? j - 27 : j;
        float c = GRID_Y[k] + (j < 0 ? -period : j > 26 ? period : 0.0);
        best = max(best, clamp((GRID_YW[k] * 0.5 - abs(local - c)) / w + 0.5, 0.0, 1.0));
    }
    return best;
}
vec4 grid_texel()
{
    vec2 uv = v_st * vec2(tex_size(0));
    vec2 w = max(fwidth(uv) * GRID_SOFT, vec2(1e-4));
    float cx = grid_cover_x(uv.x, w.x), cy = grid_cover_y(uv.y, w.y);
    vec4 upright = T_FETCH(ivec2(20, 94), 0) * 255.0;
    vec4 across = T_FETCH(ivec2(10, 4), 0) * 255.0;
    vec3 gap = T_FETCH(ivec2(149, 94), 0).rgb * 255.0;
    vec3 rgb = cx >= cy ? mix(gap, upright.rgb, cx) : mix(gap, across.rgb, cy);
    return vec4(rgb, upright.a * max(cx, cy));
}

// A glyph's place on its sheet held inside its own cell, half a texel in: the filter then takes nothing of the next glyph, also where
// multisampling shades a pixel at its middle out past the quad's edge (native.cpp, rect_quads). In texels of level 0.
vec2 in_cell(vec2 uv, vec2 size)
{
    if (v_rect.z <= v_rect.x) return uv;
    vec2 lo = v_rect.xy * size + 0.5, hi = max(v_rect.zw * size - 0.5, lo);
    return clamp(uv, lo, hi);
}

vec4 sample_tex(float lod)
{
    vec2 uv = in_cell(g_st * vec2(tex_size(0)), vec2(tex_size(0)));
    int mxl = (TEX_MODE >> 8) & 0x7f;
    bool min_linear = k_tm(8);
    ivec4 t;
    if (lod <= 0.0) {
        t = sample_level(0, uv, k_tm(4));
    } else if (mxl == 0) {
        t = sample_level(0, uv, min_linear);
    } else if (!k_tm(16)) {
        t = sample_level(min(int(lod + 0.5), mxl), uv, min_linear);
    } else {
        int l0 = min(int(lod), mxl);
        t = sample_level(l0, uv, min_linear);
        if (l0 != mxl) {
            ivec4 t1 = sample_level(l0 + 1, uv, min_linear);
            t += (t1 - t) * int((lod - float(l0)) * 256.0) >> 8;
        }
    }
    return vec4(t);
}

#ifdef TEXWIN
// D3D11's window (the user's "Делай все 5", 2026-12-03): sample_tex's texels, up to four at each of two levels, have their places
// worked out first and are fetched under one choice of the window's place (w_fetch8), where each fetch of texel chose it again;
// then the same sums as texel and sample_level, so the same bytes. (A version with sample_tex itself in each of the 16 cases took
// fxc a minute a variant.)
void w_places(int level, vec2 uv, bool linear, out ivec2 at[4], out ivec2 w)
{
    ivec2 size = tex_size(level);
    uv /= float(1 << level);
    ivec2 i;
    if (!linear) {
        i = ivec2(floor(uv));
        w = ivec2(0);
    } else {
        uv -= 0.5;
        vec2 f = floor(uv);
        i = ivec2(f);
        w = ivec2((uv - f) * 256.0);
    }
    for (int k = 0; k < 4; k++) {           // t00, t10, t01, t11
        ivec2 a = i + ivec2(k & 1, k >> 1);
        if (k_tm(1)) a.x &= size.x - 1; else a.x = clamp(a.x, 0, size.x - 1);
        if (k_tm(2)) a.y &= size.y - 1; else a.y = clamp(a.y, 0, size.y - 1);
        at[k] = a;
    }
}
// a's texels at level la (four if four, else the first), and b's at lb if two
void w_fetch8(ivec2 a[4], int la, ivec2 b[4], int lb, bool four, bool two, out vec4 f[8])
{
    for (int k = 0; k < 8; k++) f[k] = vec4(0.0);
    int L = v_tex.x >> 4;
#define X(i) { f[0] = texelFetch(texw[i], ivec3(a[0], L), la); \
               if (four) { f[1] = texelFetch(texw[i], ivec3(a[1], L), la); f[2] = texelFetch(texw[i], ivec3(a[2], L), la); \
                           f[3] = texelFetch(texw[i], ivec3(a[3], L), la); } \
               if (two) { f[4] = texelFetch(texw[i], ivec3(b[0], L), lb); \
                          if (four) { f[5] = texelFetch(texw[i], ivec3(b[1], L), lb); f[6] = texelFetch(texw[i], ivec3(b[2], L), lb); \
                                      f[7] = texelFetch(texw[i], ivec3(b[3], L), lb); } } } break;
    W_SWITCH(X)
#undef X
}
ivec4 w_texel(vec4 f)
{
    ivec4 t = ivec4(f * 255.0 + 0.5);
    if (k_pass() == 2 && !k_tm(64)) t.rgb = t.rgb / 8 * 8;     // as texel
    return t;
}
ivec4 w_level(vec4 f00, vec4 f10, vec4 f01, vec4 f11, ivec2 w, bool linear)
{
    ivec4 t00 = w_texel(f00);
    if (!linear) return t00;
    ivec4 t10 = w_texel(f10), t01 = w_texel(f01), t11 = w_texel(f11);
    ivec4 top = t00 + ((t10 - t00) * w.x >> 8), bottom = t01 + ((t11 - t01) * w.x >> 8);
    return top + ((bottom - top) * w.y >> 8);
}
vec4 sample_tex_w(float lod)
{
    vec2 uv = in_cell(g_st * vec2(tex_size(0)), vec2(tex_size(0)));
    int mxl = (TEX_MODE >> 8) & 0x7f;
    bool min_linear = k_tm(8);
    int la, lb = -1;
    bool lin;
    if (lod <= 0.0) {
        la = 0, lin = k_tm(4);
    } else if (mxl == 0) {
        la = 0, lin = min_linear;
    } else if (!k_tm(16)) {
        la = min(int(lod + 0.5), mxl), lin = min_linear;
    } else {
        la = min(int(lod), mxl), lin = min_linear;
        if (la != mxl) lb = la + 1;
    }
    ivec2 a[4], b[4], wa, wb;
    w_places(la, uv, lin, a, wa);
    if (lb >= 0) w_places(lb, uv, lin, b, wb);
    else b = a, wb = wa;
    vec4 f[8];
    w_fetch8(a, la, b, lb >= 0 ? lb : la, lin, lb >= 0, f);
    ivec4 t = w_level(f[0], f[1], f[2], f[3], wa, lin);
    if (lb >= 0) {
        ivec4 t1 = w_level(f[4], f[5], f[6], f[7], wb, lin);
        t += (t1 - t) * int((lod - float(la)) * 256.0) >> 8;
    }
    return vec4(t);
}
#define SAMPLE_TEX(lod) sample_tex_w(lod)
#else
#define SAMPLE_TEX(lod) sample_tex(lod)
#endif

// The GS's sampling by the card's own sampler (tex_mode bit 25; native_vk.cpp, pass: the user's choice of 2026-12-02 for the
// UHD 630's frame rate). The level is the GS's, by Q, given to the sampler as it is: at or below 0 the texture is magnified, above
// it the min filter and the levels as the GS takes them (nearest or linear between two, the last level at most), the wrap the
// sampler's own (a power of two each way, so REPEAT is the GS's mask). The sampler is the texture's exact one (VkTex::exact_set:
// the game's filter, no anisotropy). What differs from sample_tex is the card's arithmetic: its weights of the bilinear filter and of
// the two levels are its own fractions, not the GS's eight bits rounded down; on the stand (work/gpubench) a pixel is a byte off
// with nearest texels and linear levels (3.5 % of them), up to 3-4 bytes with bilinear on noise. One fetch for what took up to eight.
vec4 sample_card(float lod)
{
    vec2 size = vec2(tex_size(0));
    float mxl = float((TEX_MODE >> 8) & 0x7f);
    // above 0 at least 1/128: the card's level is a fixed-point number, and a level it reads as 0 is the mag filter again
    float l = lod <= 0.0 ? 0.0 : max(min(lod, mxl), 1.0 / 128.0);
    return floor(T_LOD(in_cell(g_st * size, size) / size, l) * 255.0 + 0.01);
}

// what the GS rounds down to a byte
vec3 gs(vec3 x) { return floor(x); }
float gs(float x) { return floor(x); }

#if defined(BINDLESS) && !defined(SOFT) && !defined(GS_TIE)
#define ONEPASS_ON
// ---- stage B of the plan of 2026-12-15: one pass a material -------------------------------------------------------------------
// A bin of the card's objects (native_vk.cpp, draw_passes) with the road's shine (VU1's second kick, pass 1) or a gloss body's sphere
// map (its third, pass 2) had them as two more draws of the whole bin each, Cs Ad + Cd twice over the first. Here they are made in the
// first pass (u.flags ONEPASS): the second texture read as its own pass read it, by its place in the array (u.bits16 above bit 0,
// which a run's first pass does not read: its texture is the draw's DrawData's) and its own way of sampling (u.lod_l's bits, the same:
// a run's L is its DrawData's), and its two adds made one after the other, each rounded to the frame's byte as the blender did (HDR's
// half floats: none). A strip whose own triangles lie over each other on one plane keeps the passes (native.cpp, kSeamFlag): there the
// PS2 adds the reflection for each of them, a light line on a car's body, which one pass would not have.
const int ONEPASS = 0x40000000;
// (stage B's end, 2026-12-15) one pass as the variant's own constant (native_vk.cpp, variant_spec): 0 none, so a variant without it has
// none of the code below; else 1, with 2 the sphere map, 4 the card's sampler, 8 the mirror's alpha. -1: u.flags and u.lod_l's bits
layout(constant_id = 9) const int S_ONEPASS = -1;
bool k_onepass() { return S_ONEPASS < 0 ? (u.flags & ONEPASS) != 0 : S_ONEPASS > 0; }
bool k_op_bit(int word, int bit, int k) { return S_ONEPASS < 0 ? (word & bit) != 0 : (S_ONEPASS & k) != 0; }
layout(location = 14) in vec2 v_st2;        // native.vert: the sphere map's place and colour (vuiSphericalEnvMapper)
layout(location = 15) in vec4 v_col2;
// tex_size, texel, sample_level, sample_tex and sample_card of the second texture: its place, its tex_mode; sphere: the sphere map's
// texels (5 bits of colour, as texel's pass 2)
ivec2 op_size(int slot, int mode, int level)
{
    if ((mode & 0x1000000) != 0) return max(ivec2(1 << ((mode >> 16) & 15), 1 << ((mode >> 20) & 15)) >> level, ivec2(1));
    return textureSize(texs[slot], level);
}
ivec4 op_texel(int slot, int mode, bool sphere, int level, ivec2 at, ivec2 size)
{
    if ((mode & 1) != 0) at.x &= size.x - 1; else at.x = clamp(at.x, 0, size.x - 1);
    if ((mode & 2) != 0) at.y &= size.y - 1; else at.y = clamp(at.y, 0, size.y - 1);
    ivec4 t = ivec4(texelFetch(texs[slot], at, level) * 255.0 + 0.5);
    if (sphere && (mode & 64) == 0) t.rgb = t.rgb / 8 * 8;
    return t;
}
ivec4 op_level(int slot, int mode, bool sphere, int level, vec2 uv, bool linear)
{
    ivec2 size = op_size(slot, mode, level);
    uv /= float(1 << level);
    if (!linear) return op_texel(slot, mode, sphere, level, ivec2(floor(uv)), size);
    uv -= 0.5;
    vec2 f = floor(uv);
    ivec2 i = ivec2(f), w = ivec2((uv - f) * 256.0);
    ivec4 t00 = op_texel(slot, mode, sphere, level, i, size), t10 = op_texel(slot, mode, sphere, level, i + ivec2(1, 0), size);
    ivec4 t01 = op_texel(slot, mode, sphere, level, i + ivec2(0, 1), size), t11 = op_texel(slot, mode, sphere, level, i + ivec2(1, 1), size);
    ivec4 top = t00 + ((t10 - t00) * w.x >> 8), bottom = t01 + ((t11 - t01) * w.x >> 8);
    return top + ((bottom - top) * w.y >> 8);
}
vec4 op_sample(int slot, int mode, bool sphere, vec2 st, float lod)
{
    vec2 size = vec2(op_size(slot, mode, 0));
    vec2 uv = st * size;
    if (k_op_bit(mode, 0x2000000, 4)) {     // the card's sampler (sample_card)
        float l = lod <= 0.0 ? 0.0 : max(min(lod, float((mode >> 8) & 0x7f)), 1.0 / 128.0);
        return floor(textureLod(texs[slot], uv / size, l) * 255.0 + 0.01);
    }
    int mxl = (mode >> 8) & 0x7f;
    bool min_linear = (mode & 8) != 0;
    ivec4 t;
    if (lod <= 0.0) {
        t = op_level(slot, mode, sphere, 0, uv, (mode & 4) != 0);
    } else if (mxl == 0) {
        t = op_level(slot, mode, sphere, 0, uv, min_linear);
    } else if ((mode & 16) == 0) {
        t = op_level(slot, mode, sphere, min(int(lod + 0.5), mxl), uv, min_linear);
    } else {
        int l0 = min(int(lod), mxl);
        t = op_level(slot, mode, sphere, l0, uv, min_linear);
        if (l0 != mxl) {
            ivec4 t1 = op_level(slot, mode, sphere, l0 + 1, uv, min_linear);
            t += (t1 - t) * int((lod - float(l0)) * 256.0) >> 8;
        }
    }
    return vec4(t);
}
#endif

// The card's filter (32). With the setting's anisotropy (0x10000000, native_vk.cpp's kTexOwnAf): the card's own anisotropic filter
// where it is right, the port's few reads where Intel's is not (2026-12-16 01:20, the user's «делай сразу 1-3»). The port's own filter
// of 00:41 (N reads along the footprint in every pixel) cost the UHD 630 4-5 ms a frame at every AF level (his 00:52 run). Intel's
// sampler with anisotropyEnable is wrong only where its level comes out 0 or less, where it takes the texel bigger by its softer EWA
// filter (the road by the car went soft at 23:05 and 0:09): where the footprint's short side is under a texel and its long side within
// the setting's most. Now:
// - the footprint's short side over 1.5 texels, or its long side over 1.5 times the most: the card's anisotropic read, minified (its
//   level above 0), one read;
// - a texel a pixel or more both ways: one read of texs_iso (the same image, its sampler without the anisotropy) at level 0, the
//   game's mag filter itself;
// - squeezed along, a texel over more than a pixel across (the road by the car and ahead of it): 2 reads of texs_iso along the long
//   side (4 where it is over 2 texels and the most is 4 or more), at i / (N + 1) - 1/2 of it, at the level log2(long / N), as Vulkan's
//   description of the anisotropic filter has it and as the 00:41 filter took them (its N there was the most: 2 at AF 2).
// The card's read is made in every 2 x 2 where a pixel takes it (C4a): its own derivatives need all four pixels of a quad in it. The most
// (2 << tex_mode's bits 29-30) comes with the draw's tex_mode, not in the variant's constants: a change of AF makes no variants.
vec4 card_tex(vec2 uv)
{
#ifdef BINDLESS
    if (k_tm(0x10000000)) {
        vec2 size = vec2(tex_size(0));
        vec2 dx = dFdxFine(uv), dy = dFdyFine(uv);
        vec2 px = dx * size, py = dy * size;
        float lx = dot(px, px), ly = dot(py, py);
        float long2 = max(lx, ly), short2 = min(lx, ly);
        float most = float(2 << ((TEX_MODE >> 29) & 3));
        // C4a (2026-12-17, the user's approved list): the card's anisotropic read only in a 2 x 2 where a pixel of it takes it. Its
        // derivatives need all four pixels of the quad in it, so the choice is the quad's: whether any of the four wants it, from the
        // pixels' own choices by fine derivatives (a row's two differ: one wants it; then the two rows the same way), made before any
        // branch. A quad wholly magnified or squeezed (the road by the car) no longer pays the read it threw away; where it is made it
        // is the same read as before, so the picture is the same to the bit.
        const bool wants = short2 > 2.25 || long2 > 2.25 * most * most;
        const float w = wants ? 1.0 : 0.0;
        const float row = (wants || abs(dFdxFine(w)) > 0.5) ? 1.0 : 0.0;
        const bool quad = row > 0.5 || abs(dFdyFine(row)) > 0.5;
        vec4 card = vec4(0.0);
        if (quad) card = texture(texs[v_tex.x], uv);
        if (wants) return card;
        if (long2 <= 1.0) return textureLod(texs_iso[v_tex.x], uv, 0.0);
        vec2 axis = lx >= ly ? dx : dy;
        float long_side = sqrt(long2);
        if (long2 <= 4.0 || most < 3.0) {
            float level2 = log2(long_side * 0.5);
            return 0.5 * (textureLod(texs_iso[v_tex.x], uv - axis * (1.0 / 6.0), level2) + textureLod(texs_iso[v_tex.x], uv + axis * (1.0 / 6.0), level2));
        }
        float level4 = log2(long_side * 0.25);
        return 0.25 * (textureLod(texs_iso[v_tex.x], uv - axis * 0.3, level4) + textureLod(texs_iso[v_tex.x], uv - axis * 0.1, level4) +
                       textureLod(texs_iso[v_tex.x], uv + axis * 0.1, level4) + textureLod(texs_iso[v_tex.x], uv + axis * 0.3, level4));
    }
#endif
    return T_TEX(uv);
}

// the texel at g_st by the draw's way of reading its texture
vec4 texel(float lod, vec4 c)
{
    return k_tm(0x8000) ? grid_texel() : k_tm(128) ? sample_glass(c) : k_tm(32) ? card_tex(in_cell(g_st * vec2(tex_size(0)), vec2(tex_size(0))) / vec2(tex_size(0))) * 255.0 : k_tm(0x2000000) ? sample_card(lod) : SAMPLE_TEX(lod);
}

void main()
{
    g_st = v_st;
#ifdef GS_TIE
    // A car's blended layer (native.cpp, kTieFlag): the GS's depth test compares whole numbers of Z (depth times 2^24 here), so a
    // layer on the body's own triangles, a float bit or two off them, comes out on the body's number and passes its GEQUAL. The
    // depth tested is the next whole number up from the layer's own: it passes where its whole number is the body's or more. The
    // pipeline writes no depth.
    gl_FragDepth = (floor(gl_FragCoord.z * 16777216.0) + 1.0) * (1.0 / 16777216.0);
#endif
#ifndef CLIP_FAR
    if (v_far < 0.0) discard;               // past the far plane: the depth clamp would have kept it
#endif
#ifdef SOFT
    // the soft share only goes into the last two kinds of blend; with the alpha test the texel decides the discard, so not then;
    // nor where the texel is had by the screen's derivatives (the card's filter, the menus' grid): a pixel of the 2 x 2 that left
    // here takes its part of them away from the other three (work/gpubench/verify -1: a few bytes off by 1-3 at the circle)
    if (k_blend() >= 3 && !(ALPHA_TEST && k_atest()) && !(k_textured() && (k_tm(32) || k_tm(0x8000))) && soft_none()) {
        o_col = vec4(0.0);
        return;
    }
#ifdef SOFT_ZTEST
    // nothing of the four in front: the smoke's image keeps what it has (its blends take 0 as nothing)
    float zpass = soft_ztest();
    if (zpass <= 0.0) {
        o_col = vec4(0.0);
        return;
    }
#endif
#endif
    vec4 c = floor(v_col * gl_FragCoord.w * 255.0 + 0.01);
    vec3 rgb;
    float a8;
    if (k_textured()) {
        // the GS's level goes by Q alone: (log2(1 / Q) << L) + K, and Q is 1 / w
        // (the working build, 2026-12-02: ldexp in place of the pow is the same to the bit - work/gpubench/verify -1, VERIFY_SAME, 0 of
        // 600 sets - but slower on the UHD 630: 177 instructions to 162, 26.2 ms to 23.4 on the smoke stand; left as it was)
#ifdef SOFT
        // the working build ("Расчёты на спрайт"): the port's sprites have W 1 (native.vert, v_qone), log2(1 / Q) 0 at every pixel
        float lod = k_pass() == 2 ? 0.0 : (v_qone > 0.5 || (TEX_MODE & 0x4000000) != 0 ? 0.0 : log2(1.0 / gl_FragCoord.w) * LOD_S) + (k_pass() == 0 ? v_k : 0.0);
#else
        // a sprite of Q 1 (tex_mode 0x4000000, native_vk.cpp's kTexQOne): no log2(1 / Q), also in a picture between frames, where
        // the matrix that turns it gives it a W of its own (native.cpp, mid_direct; the sun's rays in steps above 60 a second)
        float lod = k_pass() == 2 ? 0.0 : ((TEX_MODE & 0x4000000) != 0 ? 0.0 : log2(1.0 / gl_FragCoord.w) * LOD_S) + (k_pass() == 0 ? v_k : 0.0);
#endif
        // the setting's anisotropic filter: the level goes by how the texture lies on the screen, not by Q
        vec4 t = texel(lod, c);
        // SHEET: the frame before's cell of a particle's sheet over the frame's, by the picture's time (2026-12-11)
        if (k_sheet() && v_sheet_w > 0.0) {
            g_st = v_sheet_st;
            t = mix(t, texel(lod, c), v_sheet_w);
            g_st = v_st;
        }
        // the sphere map: its alpha is 1. The showroom's own map (bit 64) is 32 bits, and its alpha goes into As as any texture's
        if (k_pass() == 2 && !k_tm(64)) t.a = 128.0;
        if (k_tfx() == 1) {                   // DECAL
            rgb = t.rgb / 255.0;
            a8 = t.a;
        } else if (k_tfx() >= 2) {            // HIGHLIGHT, HIGHLIGHT2
            rgb = min(gs(c.rgb * t.rgb / 128.0) + c.a, vec3(255.0)) / 255.0;
            a8 = k_tfx() == 2 ? min(t.a + c.a, 255.0) : t.a;
        } else {
            rgb = min(gs(c.rgb * t.rgb / 128.0), vec3(255.0)) / 255.0;
            a8 = min(gs(c.a * t.a / 128.0), 255.0);
        }
    } else {
        rgb = c.rgb / 255.0;
        a8 = c.a;
    }
    if (ALPHA_TEST && k_atest() && a8 <= 48.0) discard;
#ifdef ONEPASS_ON
    // stage B: the second texture's pass and its two adds here (above); the frame's alpha is this pass's As, the Ad they read
    bool op_16 = false;                     // (the faces: the colours to 5 bits here, pass by pass)
    if (k_onepass()) {
        int word = floatBitsToInt(u.lod_l);
        bool sphere = k_op_bit(word, 0x20000000, 2);
        int slot2 = u.bits16 >> 1, mode2 = word & 0x07ffffff;
        vec4 c2 = sphere ? floor(v_col2 * gl_FragCoord.w * 255.0 + 0.01) : c;
        // its level: the road's pass's by Q alone (its L 0, no K), the sphere map's 0
        vec4 t2 = op_sample(slot2, mode2, sphere, sphere ? v_st2 : v_st, sphere ? 0.0 : log2(1.0 / gl_FragCoord.w));
        vec3 cs2 = min(gs(c2.rgb * t2.rgb / 128.0), vec3(255.0)) / 255.0;
        float ad = a8;
        // (stage B's end) the reflection's faces, 16 bits: what each pass leaves is 5 bits a colour, and Ad the FBA's 0x80 of the first
        if (k_bits16()) {
            op_16 = true;
            rgb = floor(rgb * 255.0 / 8.0 + 1e-3) * 8.0 / 255.0;
            cs2 = floor(cs2 * 255.0 / 8.0 + 1e-3) * 8.0 / 255.0;
            ad = 128.0;
        }
        vec3 add = cs2 * (255.0 / 256.0) * (ad / 255.0);
        if ((word & 0x10000000) != 0) {
            rgb += add;
            rgb += add;
        } else {
            rgb = min(floor((rgb + add) * 255.0 + 0.5), vec3(255.0)) / 255.0;
            rgb = min(floor((rgb + add) * 255.0 + 0.5), vec3(255.0)) / 255.0;
        }
        // (stage B's end) the mirror: its alpha pass after the adds wrote the second pass's As (the sphere map's texel alpha is 0x80),
        // which the mirror's quad reads
        if (k_op_bit(word, 0x08000000, 8)) a8 = min(gs(c2.a * (sphere ? 128.0 : t2.a) / 128.0), 255.0);
    }
#endif
    if (k_bits16()) {                    // what such a target keeps
#ifdef ONEPASS_ON
        if (!op_16)
#endif
        rgb = floor(rgb * 255.0 / 8.0 + 1e-3) * 8.0 / 255.0;
        // the env map's views have FBA 1 in their register block: whatever is drawn there sets the alpha bit, the clear's grey has it clear
        if (k_blend() <= 2) a8 = 128.0;
    }
    // HP2_SHADOWDEBUG: one of the game's own shadow polygons (a car with no cell of the port's map): a black and white chequer,
    // 35 % at least (native.cpp, "the shadows' colours")
    if (k_debug(0x100000) && a8 > 1.0) {
        ivec2 q = ivec2(gl_FragCoord.xy) / 5;
        rgb = vec3(float((q.x + q.y) & 1));
        a8 = max(a8, 45.0);
    }
    // and one of the track's own shadow polygons: upright stripes, its texture's colour (bits 22-24) and black
    if (k_debug(0x200000) && a8 > 1.0) {
        const vec3 kColours[8] = vec3[8](vec3(1.0, 0.1, 0.1), vec3(0.1, 0.9, 0.1), vec3(1.0, 0.9, 0.0), vec3(1.0, 0.0, 1.0),
                                         vec3(1.0, 0.5, 0.0), vec3(0.0, 0.9, 0.9), vec3(0.6, 0.3, 1.0), vec3(0.6, 0.35, 0.1));
        rgb = ((int(gl_FragCoord.x) / 4) & 1) == 0 ? kColours[(u.flags >> 22) & 7] : vec3(0.0);
        a8 = max(a8, 45.0);
    }
    // The frame's alpha holds As as it is, a byte. Cs Ad, with 0x80 as 1.0, comes to twice Cs Ad / 256: drawn twice, -3.
    if (k_blend() == 0) {
        o_col = vec4(rgb, min(a8 / 128.0, 1.0));    // what (Cs - Cd) Ad + Cd reads: a factor here, it does not pass 0x80
    } else if (k_blend() == 1) {
        o_col = vec4(rgb * (255.0 / 256.0), 0.0);
    } else if (k_blend() == 2) {
        o_col = vec4(rgb, a8 / 255.0);
    } else {
        // the factor can go past 1 on the GS: the colour takes it whole, the blend's alpha what fits
        // ... >> 7 + Cd: the GS rounds down, the blender to the nearest
        float f = k_blend() == 3 ? a8 / 128.0 : u.blend_alpha;
#ifdef SOFT
        f *= soft_share();
#ifdef SOFT_ZTEST
        f *= zpass;
#endif
#endif
        o_col = vec4(max(rgb * f - 0.49 / 255.0, vec3(0.0)), min(f, 1.0));
    }
}
