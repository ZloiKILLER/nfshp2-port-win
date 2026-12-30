#version 460
#extension GL_GOOGLE_include_directive : require
// A photograph's look over the finished picture of the world: a film or a filter, and one effect of a camera or a tape.
layout(push_constant) uniform Push {
    vec4 size;          // of its place in the window, and where that begins
    vec4 photo;         // the effect; a number that changes with each picture; day + 32 month + 512 (year - 2000); minutes since midnight
    int look;           // the film or filter, 0: none
    float past_white;   // past_white.glsl
} u;
#include "past_white.glsl"
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o_color;

uvec3 hash(uvec3 v)                   // pcg3d
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec3 sat(vec3 c, float s) { float l = luma(c); return vec3(l) + (c - vec3(l)) * s; }
vec3 light_at(vec2 at) { return textureLod(scene, clamp(at, vec2(0.5), u.size.xy - 0.5) / u.size.xy, 0.0).rgb; }
vec3 seen(vec2 at) { return min(light_at(at), 1.0); }                       // the finished picture at one of its pixels

// The VHS effect's on-screen display, as a VCR's (the user's reference, 2026-12-02): VCR OSD Mono's own letters (Riciery Leal,
// dafont.com, "100% Free"), white, no outline, on the font's own grid: a cell 10 x 14, an advance of 12, a 320th of the view's
// height a pixel. The letters: 0-9 . : - space, the play sign (14), the dot (15, red), A B C D E F G J L M N O P
// R S T U V Y (16 on); a row a number, bit 9 the left (made by work/nshots' vcr_font.py, which drew the preview by the same table).
const int kGlyphs[35 * 14] = int[35 * 14](
    252, 510, 903, 771, 783, 799, 827, 883, 995, 963, 771, 903, 510, 252, 48, 112, 240, 240, 48, 48, 48,
    48, 48, 48, 48, 48, 252, 252, 252, 510, 903, 771, 3, 7, 254, 508, 896, 768, 768, 768, 1023, 1023,
    252, 510, 903, 771, 3, 7, 62, 62, 7, 3, 771, 903, 510, 252, 12, 28, 60, 124, 236, 460, 908,
    780, 1023, 1023, 12, 12, 12, 12, 1023, 1023, 768, 768, 1020, 1022, 7, 3, 3, 3, 771, 903, 510, 252,
    252, 510, 903, 771, 768, 768, 1020, 1022, 775, 771, 771, 903, 510, 252, 1023, 1023, 3, 3, 7, 14, 28,
    56, 48, 48, 48, 48, 48, 48, 252, 510, 903, 771, 771, 903, 510, 510, 903, 771, 771, 903, 510, 252,
    252, 510, 903, 771, 771, 899, 511, 255, 3, 3, 771, 903, 510, 252, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 96, 96, 0, 0, 96, 96, 0, 0, 0, 0, 0, 0, 96, 96, 0, 0,
    0, 0, 0, 0, 0, 0, 510, 510, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 768, 960, 1008, 1020, 1023, 1023, 1020, 1008, 960, 768, 0, 0,
    0, 0, 0, 120, 252, 510, 510, 510, 510, 252, 120, 0, 0, 0, 48, 120, 252, 462, 903, 771, 771,
    771, 1023, 1023, 771, 771, 771, 771, 1020, 1022, 775, 771, 771, 775, 1022, 1022, 775, 771, 771, 775, 1022, 1020,
    252, 510, 903, 771, 768, 768, 768, 768, 768, 768, 771, 903, 510, 252, 1020, 1022, 775, 771, 771, 771, 771,
    771, 771, 771, 771, 775, 1022, 1020, 1023, 1023, 768, 768, 768, 768, 1020, 1020, 768, 768, 768, 768, 1023, 1023,
    1023, 1023, 768, 768, 768, 768, 1020, 1020, 768, 768, 768, 768, 768, 768, 252, 510, 903, 771, 768, 768, 799,
    799, 771, 771, 771, 903, 510, 252, 63, 63, 12, 12, 12, 12, 12, 12, 12, 12, 780, 924, 504, 240,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 1023, 1023, 771, 771, 903, 975, 1023, 891, 819,
    819, 771, 771, 771, 771, 771, 771, 771, 771, 771, 899, 963, 995, 883, 827, 799, 783, 775, 771, 771, 771,
    252, 510, 903, 771, 771, 771, 771, 771, 771, 771, 771, 903, 510, 252, 1020, 1022, 775, 771, 771, 775, 1022,
    1020, 768, 768, 768, 768, 768, 768, 1020, 1022, 775, 771, 771, 775, 1022, 1020, 880, 824, 796, 782, 775, 771,
    252, 510, 903, 771, 768, 896, 508, 254, 7, 3, 771, 903, 510, 252, 1023, 1023, 48, 48, 48, 48, 48,
    48, 48, 48, 48, 48, 48, 48, 771, 771, 771, 771, 771, 771, 771, 771, 771, 771, 771, 903, 510, 252,
    771, 771, 771, 771, 771, 771, 771, 771, 771, 903, 462, 252, 120, 48, 771, 771, 771, 771, 771, 903, 462,
    252, 120, 48, 48, 48, 48, 48);
const int kMonths[36] = int[36](23, 16, 26, 21, 20, 17, 25, 16, 29, 16, 28, 29, 25, 16, 34, 23, 32, 26, 23, 32, 24, 16, 32, 22, 30, 20, 28, 27, 18, 31, 26, 27, 33, 19, 20, 18);
int char(int line, int i)             // 0 "PLAY >", 1 "REC *", 2 "--:--", 3 "AM 11:08", 4 "DEC. 02 2026"; -1 past the end
{
    if (line == 0) return i == 0 ? 28 : i == 1 ? 24 : i == 2 ? 16 : i == 3 ? 34 : i == 4 ? 13 : i == 5 ? 14 : -1;
    if (line == 1) return i == 0 ? 29 : i == 1 ? 20 : i == 2 ? 18 : i == 3 ? 13 : i == 4 ? 15 : -1;
    if (line == 2) return i == 2 ? 11 : i < 5 ? 12 : -1;
    int clock = int(u.photo.w + 0.5), date = int(u.photo.z + 0.5);
    if (line == 3) {
        int h = clock / 60, m = clock % 60, h12 = h % 12 == 0 ? 12 : h % 12;
        return i == 0 ? (h >= 12 ? 28 : 16) : i == 1 ? 25 : i == 2 ? 13 : i == 3 ? h12 / 10 : i == 4 ? h12 % 10 :
               i == 5 ? 11 : i == 6 ? m / 10 : i == 7 ? m % 10 : -1;
    }
    int d = date % 32, mo = clamp((date / 32) % 16, 1, 12) - 1, y = 2000 + date / 512;
    return i < 3 ? kMonths[mo * 3 + i] : i == 3 ? 10 : i == 4 ? 13 : i == 5 ? d / 10 : i == 6 ? d % 10 : i == 7 ? 13 :
           i == 8 ? y / 1000 : i == 9 ? (y / 100) % 10 : i == 10 ? (y / 10) % 10 : i == 11 ? y % 10 : -1;
}
int glyph(vec2 q, vec2 origin, int line, int len)     // q and origin in the font's pixels: the letter lit there, or -1
{
    vec2 r = q - origin;
    if (r.x < 0.0 || r.y < 0.0 || r.y >= 14.0 || r.x >= float(len * 12)) return -1;
    int i = int(r.x) / 12, cx = int(r.x) % 12, cy = int(r.y), g = char(line, i);
    if (cx >= 10 || g < 0) return -1;
    return ((kGlyphs[g * 14 + cy] >> (9 - cx)) & 1) != 0 ? g : -1;
}

// Chromatic Aberration: red a little larger, blue a little smaller about the view's middle, the corners a little darker
vec3 aberration(vec2 at)
{
    vec2 mid = 0.5 * u.size.xy;
    const float k = 0.015;
    return vec3(seen(mid + (at - mid) / (1.0 + k)).r, seen(at).g, seen(mid + (at - mid) / (1.0 - k)).b);
}
// VHS: the brightness sharp, the colour smeared along the line and late by a little (a tape's colour is a quarter as sharp)
vec3 vhs(vec2 at)
{
    float step_ = u.size.y / 240.0;
    vec3 chroma = vec3(0.0);
    for (int i = 0; i < 8; i++) {
        vec3 t = seen(at - vec2((float(i) + 0.5) * step_, 0.0));
        chroma += t - vec3(luma(t));
    }
    return vec3(luma(seen(at))) + chroma / 8.0 * 1.15;
}

void main()
{
    int own = int(u.photo.x + 0.5);
    vec2 vs = u.size.xy, at = gl_FragCoord.xy - u.size.zw, rel = at;
    vec3 c = own == 3 ? aberration(at) : own == 4 ? vhs(at) : seen(at);
    float l = luma(c);
    vec2 half_size = 0.5 * vs;
    vec2 q = (at - 0.5 * vs) / half_size;
    float edge = smoothstep(0.45, 1.45, length(q * vec2(1.0, 0.8)));       // 0 in the middle, 1 at the corners
    vec3 sepia = vec3(dot(c, vec3(0.393, 0.769, 0.189)), dot(c, vec3(0.349, 0.686, 0.168)), dot(c, vec3(0.272, 0.534, 0.131)));
    if (u.look == 1) c = sepia;
    else if (u.look == 2) c = vec3(smoothstep(0.06, 0.94, l)) * (1.0 - 0.5 * edge);
    else if (u.look == 3) {          // Cinematic: teal in the shadows, orange in the lights, a little more contrast
        c = (mix(vec3(l), c, 1.1) - 0.5) * 1.08 + 0.5;
        c = mix(c * vec3(0.84, 1.0, 1.10) + vec3(0.0, 0.01, 0.03), c * vec3(1.12, 1.0, 0.84), smoothstep(0.25, 0.75, l));
    } else if (u.look == 4) {        // Bleach Bypass: the grey laid over the colour (overlay), half the saturation, hard contrast
        vec3 lo = 2.0 * c * l, hi = 1.0 - 2.0 * (1.0 - c) * (1.0 - l);
        vec3 ov = mix(lo, hi, step(0.5, c));
        c = mix(vec3(dot(ov, vec3(0.299, 0.587, 0.114))), ov, 0.5);
    } else if (u.look == 5) {        // Cross Process: red and green curves steeper, blue flattened and lifted
        c = vec3(smoothstep(0.04, 0.96, c.r), pow(max(c.g, 0.0), 0.9) * 1.04, c.b * 0.72 + 0.12);
    }
    else if (u.look == 6) c = (mix(mix(vec3(l), c, 0.7), sepia, 0.4) * 0.84 + 0.07) * (1.0 - 0.35 * edge);
    else if (u.look == 7) c = c * (1.0 - 0.55 * edge);
    else if (u.look == 8) c = vec3(c.g);   // Black & White: the game's own (mode 1 above: the grey is the green)
    // the film looks of 2026-12-02 (the user chose them from a sheet of previews, work/nshots/fx_ideas.png)
    else if (u.look == 9) {          // Portra: warm and soft, the shadows lifted, a little less colour
        c = sat(c, 0.88) * vec3(1.06, 1.0, 0.9) * 0.9 + vec3(0.07, 0.06, 0.05);
        c += 0.06 * sin(3.14159265 * clamp(c, 0.0, 1.0));
    } else if (u.look == 10) {       // Cinestill 800T: cold (tungsten film by day), harder, a red glow round what is bright (halation)
        c = clamp((c * vec3(0.84, 0.96, 1.14) - 0.5) * 1.12 + 0.52, 0.0, 1.0);
        float glow = 0.0, r = 0.012 * vs.y;
        for (int i = 0; i < 12; i++) {
            float a = float(i) * 0.5235988 + (i >= 6 ? 0.26 : 0.0), rr = i >= 6 ? 2.0 * r : r;
            glow += smoothstep(0.45, 0.85, luma(seen(at + vec2(cos(a), sin(a)) * rr)));
        }
        c += glow / 12.0 * vec3(1.0, 0.25, 0.08) * 0.9;
    } else if (u.look == 11) {       // Classic Chrome: muted, the shadows cooler, the lights warmer, a little contrast
        c = sat(c, 0.62);
        float lc = luma(c);
        c += (1.0 - lc) * vec3(-0.045, 0.0, 0.045) + lc * vec3(0.03, 0.01, -0.02);
        c = clamp((c - 0.5) * 1.12 + 0.5, 0.0, 1.0) * 0.95 + 0.02;
    } else if (u.look == 12) {       // Synthwave: the brightness through violet, pink and cyan
        float t = clamp((l - 0.05) * 1.6, 0.0, 1.0);
        c = t < 0.5 ? mix(vec3(0.10, 0.02, 0.25), vec3(0.95, 0.22, 0.62), t * 2.0)
                    : mix(vec3(0.95, 0.22, 0.62), vec3(0.45, 0.95, 1.0), t * 2.0 - 1.0);
    } else if (u.look == 13) {       // Infrared: green to red, as the colour infrared film had it
        c = clamp((vec3(clamp(c.g * 1.9 + c.r * 0.3, 0.0, 1.0), c.r * 0.9, c.b * 1.05) - 0.5) * 1.15 + 0.55, 0.0, 1.0);
    } else if (u.look == 14) c = sat(c, 0.8) * 0.78 + 0.13;      // Faded Matte: the blacks grey, the whites dimmed
    else if (u.look == 15) {         // Thermal: the brightness through a heat camera's colours
        float t = clamp(l * 2.3, 0.0, 1.0) * 4.0;
        const vec3 kHeat[5] = vec3[5](vec3(0.02, 0.0, 0.15), vec3(0.35, 0.0, 0.6), vec3(0.9, 0.1, 0.3), vec3(1.0, 0.6, 0.0), vec3(1.0, 1.0, 0.7));
        int i = min(int(t), 3);
        c = mix(kHeat[i], kHeat[i + 1], t - float(i));
    }
    if (own == 1) {                 // Film Grain: grey, a pixel of 720 lines a grain, more in the shadows and the middle, a new one each frame
        float cell = max(1.0, floor(u.size.y / 720.0 + 0.5));
        uvec3 h = hash(uvec3(uvec2(at / cell), uint(u.photo.y)));
        float g = (float(h.x & 0xffffu) + float(h.y & 0xffffu)) / 65535.0 - 1.0;
        float lc = dot(clamp(c, 0.0, 1.0), vec3(0.299, 0.587, 0.114));
        c += g * 0.085 * (1.0 - 0.6 * lc);
    }
    if (own == 2) {                 // Letterbox: the view at 2.39 : 1, black above and below
        float bar = max(0.5 * (vs.y - vs.x / 2.39), 0.0), y = at.y;
        if (y < bar || y > vs.y - bar) c = vec3(0.0);
    }
    if (own == 4) {                 // VHS: 240 lines, every second darker, the tape's noise, a VCR's display
        // The halves: at some sizes a pixel's middle lies on the very edge of a line, and each card would round it its own way.
        float line = floor((rel.y * 240.0 + 0.5) / vs.y);
        c *= mod(line, 2.0) < 0.5 ? 1.0 : 0.86;
        uvec3 h = hash(uvec3(uvec2(at), uint(u.photo.y)));
        c += (float(h.x & 0xffffu) / 65535.0 - 0.5) * 0.08;
        c = c * 1.05 + 0.03;
        // the display: the font's pixels a 320th of the height, the lines
        vec2 q = floor((rel * 320.0 + 0.5) / vs.y), wu = floor((vs * 320.0 + 0.5) / vs.y);
        int g = -1;
        if (g < 0) g = glyph(q, vec2(31.0, 29.0), 0, 6);
        if (g < 0) g = glyph(q, vec2(31.0, 57.0), 1, 5);
        if (g < 0) g = glyph(q, vec2(wu.x - 31.0 - 94.0, 254.0), 3, 8);
        if (g < 0) g = glyph(q, vec2(wu.x - 31.0 - 142.0, 280.0), 4, 12);
        if (g >= 0) c = g == 15 ? vec3(0.9, 0.12, 0.12) : vec3(0.95);
    }
    if (own == 6) {                 // Light Leak: warm patches burnt in from the edges, laid on as light (screen)
        vec2 f = rel / vs;
        vec3 lk = vec3(0.0);
        const vec4 kSpot[3] = vec4[3](vec4(-0.05, 0.15, 0.55, 0.0), vec4(0.0, 0.85, 0.4, 1.0), vec4(1.02, -0.05, 0.3, 2.0));
        const vec3 kTint[3] = vec3[3](vec3(1.0, 0.35, 0.05), vec3(1.0, 0.1, 0.15), vec3(1.0, 0.75, 0.3));
        for (int i = 0; i < 3; i++) {
            float d = length(vec2(f.x - kSpot[i].x, (f.y - kSpot[i].y) * 0.6));
            lk += pow(clamp(1.0 - d / kSpot[i].z, 0.0, 1.0), 1.6) * kTint[i];
        }
        c = 1.0 - (1.0 - clamp(c, 0.0, 1.0)) * (1.0 - clamp(lk, 0.0, 1.0) * 0.85);
    }
    // The look is of what lies within white; a place that is lighter stays so many times lighter.
    vec3 light = u.past_white > 1.0 ? light_at(at) : vec3(0.0);
    o_color = vec4(past_white(clamp(c, 0.0, 1.0) * max(max(light.r, max(light.g, light.b)), 1.0), u.past_white), 1.0);
}
