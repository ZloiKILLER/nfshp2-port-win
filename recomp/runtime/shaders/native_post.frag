#version 450
// What eDisplayFrame lays over the frame by each pixel's depth or its own colour. The GS got the depth by copying Z into
// the frame's alpha, Z >> 8 or 255 past 0xffff (weather-fog.md); here the depth buffer is read as it is. The palette is linear.
layout(push_constant) uniform Push {
    int mode;           // 0 fog, 1 black and white, 2 depth of field as the GS had it, 3 the port's (smooth), 4 both: left the GS's, right the port's;
                        // 6, 7 the port's at the picture's size, across and down (dof_line)
    int row;            // of the palette image
    vec2 size;          // the picture
    float lod;          // the level of the picture that is one GS pixel a texel
    vec2 scale;         // the picture's pixels to a GS pixel
    vec2 origin;        // where the 512 x 448 of the GS start in the picture
    vec4 rect;          // the view in the picture's pixels: left, top, right, bottom
#ifdef PHOTO
    vec4 photo;         // Photo Mode: its own effect (photomode.cpp, pc_photo_own_effect), a frame's number for the grain, the PC's
                        // date (day + 32 month + 512 (year - 2000)) and time (minutes of the day) for the VHS stamp
#endif
} u;
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 0, binding = 1) uniform sampler2D palette;
layout(set = 0, binding = 2) uniform sampler2D scene;
layout(location = 0) out vec4 o_col;

// A texel of the GS's half buffer, in GS pixels: the two jitter passes, (0, 0) and (+2, +2), each at FIX 64 over a clear buffer. A pass reads
// the frame at twice the half buffer's pixel, bilinear.
vec3 half_texel(ivec2 h)
{
    vec2 size = vec2(textureSize(scene, 0));
    vec3 a = floor(textureLod(scene, (u.origin + vec2(h * 2) * u.scale) / size, u.lod).rgb * 255.0 + 0.5);
    vec3 b = floor(textureLod(scene, (u.origin + vec2(h * 2 + 2) * u.scale) / size, u.lod).rgb * 255.0 + 0.5);
    return floor(a / 2.0) + floor(b / 2.0);
}

// The last pass stretches it over the frame from half a pixel back: at GS pixel x it reads x / 2 + 0.25, bilinear.
vec3 half_buffer()
{
    vec2 at = floor((gl_FragCoord.xy - u.origin) / u.scale) * 0.5 + 0.25 - 0.5;
    vec2 f = floor(at), w = floor((at - f) * 256.0) / 256.0;
    ivec2 i = ivec2(f);
    vec3 top = mix(half_texel(i), half_texel(i + ivec2(1, 0)), w.x);
    vec3 bottom = mix(half_texel(i + ivec2(0, 1)), half_texel(i + ivec2(1, 1)), w.x);
    return floor(mix(floor(top), floor(bottom), w.y)) / 255.0;
}

// The same blur without the GS's pixels, for a picture larger than the GS's. The half buffer is two taps two pixels apart, each the average
// of 2 x 2, stretched back over the frame by a bilinear filter: a box 4 GS pixels wide under a tent 2 wide, which is near a Gaussian of
// sigma 1.41 GS pixels. That Gaussian is taken here from the level of the picture that is a GS pixel a texel, where every pixel of the
// picture has its own place: its 5 x 5 weights as 3 x 3 bilinear taps. Nothing is rounded down to a GS pixel or to a byte, so the blur has
// no blocks and no steps; it does not reach past the view (the other player's half, the bars).
vec3 soft_buffer()
{
    const float off = 1.3208, w0 = 0.3036, w1 = 0.3482;
    vec2 size = vec2(textureSize(scene, 0));
    vec3 sum = vec3(0.0);
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            vec2 at = clamp(gl_FragCoord.xy + vec2(i, j) * off * u.scale, u.rect.xy + 0.5, u.rect.zw - 0.5);
            sum += textureLod(scene, at / size, u.lod).rgb * (i == 0 ? w0 : w1) * (j == 0 ? w0 : w1);
        }
    return sum;
}

// The same blur at the picture's size (2026-12-16, the user's «DoF на полном разрешении сделай только на Maximum пресете детализации»;
// native_vk.cpp, dof_full_now): the Gaussian of sigma 1.41 GS pixels (1.41 times u.scale in the picture's pixels) from the picture's own
// first level, not its level of a GS pixel a texel, in two passes: across (mode 6, from the scene's copy into an image of its own) and
// down (mode 7, from that image, by the depth's amounts as mode 3). Two neighbouring weights a bilinear read each; out to 3 sigma; not
// past the view.
vec3 dof_line(vec2 dir, float sigma)
{
    vec2 size = vec2(textureSize(scene, 0));
    vec2 lo = u.rect.xy + 0.5, hi = u.rect.zw - 0.5;
    vec3 sum = textureLod(scene, clamp(gl_FragCoord.xy, lo, hi) / size, 0.0).rgb;
    float total = 1.0;
    int reach = int(ceil(3.0 * sigma));
    float k2 = -0.5 / (sigma * sigma);
    for (int k = 1; k <= reach; k += 2) {
        float w1 = exp(float(k * k) * k2), w2 = exp(float((k + 1) * (k + 1)) * k2);
        float w = w1 + w2, off = (float(k) * w1 + float(k + 1) * w2) / w;
        sum += (textureLod(scene, clamp(gl_FragCoord.xy + dir * off, lo, hi) / size, 0.0).rgb +
                textureLod(scene, clamp(gl_FragCoord.xy - dir * off, lo, hi) / size, 0.0).rgb) * w;
        total += 2.0 * w;
    }
    return sum / total;
}

#ifdef PHOTO
// ---- Photo Mode's own effects (photomode.cpp; native.cpp, HOOK_eAttachBlackAndWhite) ----
uvec3 photo_hash(uvec3 v)                   // pcg3d
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}

float photo_luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec3 photo_sat(vec3 c, float s) { float l = photo_luma(c); return vec3(l) + (c - vec3(l)) * s; }
vec3 photo_scene(vec2 at)                   // the view's picture at a pixel of the picture, kept inside the view
{
    return textureLod(scene, clamp(at, u.rect.xy + 0.5, u.rect.zw - 0.5) / u.size, 0.0).rgb;
}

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
int photo_char(int line, int i)             // 0 "PLAY >", 1 "REC *", 2 "--:--", 3 "AM 11:08", 4 "DEC. 02 2026"; -1 past the end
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
int photo_glyph(vec2 q, vec2 origin, int line, int len)     // q and origin in the font's pixels: the letter lit there, or -1
{
    vec2 r = q - origin;
    if (r.x < 0.0 || r.y < 0.0 || r.y >= 14.0 || r.x >= float(len * 12)) return -1;
    int i = int(r.x) / 12, cx = int(r.x) % 12, cy = int(r.y), g = photo_char(line, i);
    if (cx >= 10 || g < 0) return -1;
    return ((kGlyphs[g * 14 + cy] >> (9 - cx)) & 1) != 0 ? g : -1;
}

// Chromatic Aberration: red a little larger, blue a little smaller about the view's middle, the corners a little darker
vec3 photo_aberration(vec2 at)
{
    vec2 mid = 0.5 * (u.rect.xy + u.rect.zw);
    const float k = 0.015;
    return vec3(photo_scene(mid + (at - mid) / (1.0 + k)).r, photo_scene(at).g, photo_scene(mid + (at - mid) / (1.0 - k)).b);
}
// VHS: the brightness sharp, the colour smeared along the line and late by a little (a tape's colour is a quarter as sharp)
vec3 photo_vhs(vec2 at)
{
    float step_ = (u.rect.w - u.rect.y) / 240.0;
    vec3 chroma = vec3(0.0);
    for (int i = 0; i < 8; i++) {
        vec3 t = photo_scene(at - vec2((float(i) + 0.5) * step_, 0.0));
        chroma += t - vec3(photo_luma(t));
    }
    return vec3(photo_luma(photo_scene(at))) + chroma / 8.0 * 1.15;
}
#endif

void main()
{
    vec2 uv = gl_FragCoord.xy / u.size;
    // Stage D (2026-12-15, native_vk.cpp's draw_fx, HP2_FXSKIP): bit 16 of the mode, the pixels this leaves as they are not touched;
    // bit 32, the darkening fog's blend (dst * As): those at full alpha, else those at none (src 0 + dst * (1 - As))
    int mode = u.mode & 15;
    bool skip = (u.mode & 16) != 0, darken = (u.mode & 32) != 0;
    if (mode == 1) {
        float g = textureLod(scene, uv, 0.0).g;     // the grey is the green
        o_col = vec4(g, g, g, 1.0);
        return;
    }
    if (mode == 8) {                        // D1: this 8 x 8 tile of the picture has a pixel the depth of field blurs (as the pass down's a > 0)
        ivec2 t = ivec2(gl_FragCoord.xy) * 8;
        ivec2 lim = ivec2(u.size) - 1;
        bool any = false;
        for (int j = 0; j < 8 && !any; j++)
            for (int i = 0; i < 8 && !any; i++) {
                ivec2 q = min(t + ivec2(i, j), lim);
                float z = texelFetch(depth, q, 0).r * 16777216.0;
                int k = z > 65535.0 ? 255 : int(z) >> 8;
                vec4 p = texelFetch(palette, ivec2(k, u.row), 0);
                vec4 next = texelFetch(palette, ivec2(min(k + 1, 255), u.row), 0);
                p = mix(p, next, z > 65535.0 ? 0.0 : fract(z / 256.0));
                any = min(p.a * 255.0 / 128.0, 1.0) > 0.0;
            }
        o_col = vec4(any ? 1.0 : 0.0, 0.0, 0.0, 1.0);
        return;
    }
    if (mode == 6) {                        // the depth of field at the picture's size, across: every pixel of the view
        // D1 (bit 64): only where a tile the pass down reads this pixel for is marked (the mask in the depth's place): its reach out
        // to 3 sigma, its bilinear read a row past it, a row more for safety, in this column, within the view
        if ((u.mode & 64) != 0) {
            int reach = int(ceil(3.0 * 1.41421 * u.scale.y)) + 2;
            int y = int(gl_FragCoord.y), tx = int(gl_FragCoord.x) / 8;
            int y0 = max(y - reach, int(u.rect.y)) / 8, y1 = min(y + reach, int(u.rect.w) - 1) / 8;
            bool need = false;
            for (int ty = y0; ty <= y1 && !need; ty++) need = texelFetch(depth, ivec2(tx, ty), 0).r > 0.5;
            if (!need) discard;
        }
        o_col = vec4(dof_line(vec2(1.0, 0.0), 1.41421 * u.scale.x), 1.0);
        return;
    }
#ifdef PHOTO
    // Photo Mode's filters (a trial build's only: CMake HP2_DEBUGCAM, photomode.cpp), the filter's number in row: over the view
    // as the black and white is, before the 2D. 1 Sepia, 2 Noir, 3 Cinematic, 4 Bleach Bypass, 5 Cross Process, 6 Vintage, 7 Vignette,
    // 8 Black & White (a filter since 2026-12-02, the user), 9 Portra, 10 Cinestill 800T, 11 Classic Chrome, 12 Synthwave, 13 Infrared,
    // 14 Faded Matte, 15 Thermal; 0 none. The own effect in photo.x: 1 Film Grain, 2 Letterbox, 3 Chromatic Aberration, 4 VHS,
    // 6 Light Leak (one at a time; a filter goes over any; 5 Comic and 7 Polaroid were taken out)
    // (Vivid, Warm and Cold went on 2026-12-02: Display's Colours have them, the user: "so as not to repeat the settings")
    if (mode == 5) {
        int own = int(u.photo.x + 0.5);
        vec2 vs = max(u.rect.zw - u.rect.xy, vec2(1.0)), at = gl_FragCoord.xy, rel = at - u.rect.xy;
        vec3 c = own == 3 ? photo_aberration(at) : own == 4 ? photo_vhs(at) : photo_scene(at);
        float l = photo_luma(c);
        vec2 half_size = 0.5 * vs;
        vec2 q = (gl_FragCoord.xy - 0.5 * (u.rect.xy + u.rect.zw)) / half_size;
        float edge = smoothstep(0.45, 1.45, length(q * vec2(1.0, 0.8)));       // 0 in the middle, 1 at the corners
        vec3 sepia = vec3(dot(c, vec3(0.393, 0.769, 0.189)), dot(c, vec3(0.349, 0.686, 0.168)), dot(c, vec3(0.272, 0.534, 0.131)));
        if (u.row == 1) c = sepia;
        else if (u.row == 2) c = vec3(smoothstep(0.06, 0.94, l)) * (1.0 - 0.5 * edge);
        else if (u.row == 3) {          // Cinematic: teal in the shadows, orange in the lights, a little more contrast
            c = (mix(vec3(l), c, 1.1) - 0.5) * 1.08 + 0.5;
            c = mix(c * vec3(0.84, 1.0, 1.10) + vec3(0.0, 0.01, 0.03), c * vec3(1.12, 1.0, 0.84), smoothstep(0.25, 0.75, l));
        } else if (u.row == 4) {        // Bleach Bypass: the grey laid over the colour (overlay), half the saturation, hard contrast
            vec3 lo = 2.0 * c * l, hi = 1.0 - 2.0 * (1.0 - c) * (1.0 - l);
            vec3 ov = mix(lo, hi, step(0.5, c));
            c = mix(vec3(dot(ov, vec3(0.299, 0.587, 0.114))), ov, 0.5);
        } else if (u.row == 5) {        // Cross Process: red and green curves steeper, blue flattened and lifted
            c = vec3(smoothstep(0.04, 0.96, c.r), pow(max(c.g, 0.0), 0.9) * 1.04, c.b * 0.72 + 0.12);
        }
        else if (u.row == 6) c = (mix(mix(vec3(l), c, 0.7), sepia, 0.4) * 0.84 + 0.07) * (1.0 - 0.35 * edge);
        else if (u.row == 7) c = c * (1.0 - 0.55 * edge);
        else if (u.row == 8) c = vec3(c.g);   // Black & White: the game's own (mode 1 above: the grey is the green)
        // the film looks of 2026-12-02 (the user chose them from a sheet of previews, work/nshots/photo_fx_ideas.png)
        else if (u.row == 9) {          // Portra: warm and soft, the shadows lifted, a little less colour
            c = photo_sat(c, 0.88) * vec3(1.06, 1.0, 0.9) * 0.9 + vec3(0.07, 0.06, 0.05);
            c += 0.06 * sin(3.14159265 * clamp(c, 0.0, 1.0));
        } else if (u.row == 10) {       // Cinestill 800T: cold (tungsten film by day), harder, a red glow round what is bright (halation)
            c = clamp((c * vec3(0.84, 0.96, 1.14) - 0.5) * 1.12 + 0.52, 0.0, 1.0);
            float glow = 0.0, r = 0.012 * vs.y;
            for (int i = 0; i < 12; i++) {
                float a = float(i) * 0.5235988 + (i >= 6 ? 0.26 : 0.0), rr = i >= 6 ? 2.0 * r : r;
                glow += smoothstep(0.45, 0.85, photo_luma(photo_scene(at + vec2(cos(a), sin(a)) * rr)));
            }
            c += glow / 12.0 * vec3(1.0, 0.25, 0.08) * 0.9;
        } else if (u.row == 11) {       // Classic Chrome: muted, the shadows cooler, the lights warmer, a little contrast
            c = photo_sat(c, 0.62);
            float lc = photo_luma(c);
            c += (1.0 - lc) * vec3(-0.045, 0.0, 0.045) + lc * vec3(0.03, 0.01, -0.02);
            c = clamp((c - 0.5) * 1.12 + 0.5, 0.0, 1.0) * 0.95 + 0.02;
        } else if (u.row == 12) {       // Synthwave: the brightness through violet, pink and cyan
            float t = clamp((l - 0.05) * 1.6, 0.0, 1.0);
            c = t < 0.5 ? mix(vec3(0.10, 0.02, 0.25), vec3(0.95, 0.22, 0.62), t * 2.0)
                        : mix(vec3(0.95, 0.22, 0.62), vec3(0.45, 0.95, 1.0), t * 2.0 - 1.0);
        } else if (u.row == 13) {       // Infrared: green to red, as the colour infrared film had it
            c = clamp((vec3(clamp(c.g * 1.9 + c.r * 0.3, 0.0, 1.0), c.r * 0.9, c.b * 1.05) - 0.5) * 1.15 + 0.55, 0.0, 1.0);
        } else if (u.row == 14) c = photo_sat(c, 0.8) * 0.78 + 0.13;      // Faded Matte: the blacks grey, the whites dimmed
        else if (u.row == 15) {         // Thermal: the brightness through a heat camera's colours
            float t = clamp(l * 2.3, 0.0, 1.0) * 4.0;
            const vec3 kHeat[5] = vec3[5](vec3(0.02, 0.0, 0.15), vec3(0.35, 0.0, 0.6), vec3(0.9, 0.1, 0.3), vec3(1.0, 0.6, 0.0), vec3(1.0, 1.0, 0.7));
            int i = min(int(t), 3);
            c = mix(kHeat[i], kHeat[i + 1], t - float(i));
        }
        if (own == 1) {                 // Film Grain: grey, a pixel of 720 lines a grain, more in the shadows and the middle, a new one each frame
            float cell = max(1.0, floor(u.size.y / 720.0 + 0.5));
            uvec3 h = photo_hash(uvec3(uvec2(gl_FragCoord.xy / cell), uint(u.photo.y)));
            float g = (float(h.x & 0xffffu) + float(h.y & 0xffffu)) / 65535.0 - 1.0;
            float lc = dot(clamp(c, 0.0, 1.0), vec3(0.299, 0.587, 0.114));
            c += g * 0.085 * (1.0 - 0.6 * lc);
        }
        if (own == 2) {                 // Letterbox: the view at 2.39 : 1, black above and below
            float bar = max(0.5 * (vs.y - vs.x / 2.39), 0.0), y = gl_FragCoord.y - u.rect.y;
            if (y < bar || y > vs.y - bar) c = vec3(0.0);
        }
        if (own == 4) {                 // VHS: 240 lines, every second darker, the tape's noise, a VCR's display
            float line = floor(rel.y / (vs.y / 240.0));
            c *= mod(line, 2.0) < 0.5 ? 1.0 : 0.86;
            uvec3 h = photo_hash(uvec3(uvec2(gl_FragCoord.xy), uint(u.photo.y)));
            c += (float(h.x & 0xffffu) / 65535.0 - 0.5) * 0.08;
            c = c * 1.05 + 0.03;
            // the display: the font's pixels a 320th of the height, the lines
            float px = vs.y / 320.0;
            vec2 q = floor(rel / px), wu = floor(vs / px);
            int g = -1;
            if (g < 0) g = photo_glyph(q, vec2(31.0, 29.0), 0, 6);
            if (g < 0) g = photo_glyph(q, vec2(31.0, 57.0), 1, 5);
            if (g < 0) g = photo_glyph(q, vec2(wu.x - 31.0 - 94.0, 254.0), 3, 8);
            if (g < 0) g = photo_glyph(q, vec2(wu.x - 31.0 - 142.0, 280.0), 4, 12);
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
        o_col = vec4(clamp(c, 0.0, 1.0), 1.0);
        return;
    }
#endif
    float z = texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r * 16777216.0;
    int i = z > 65535.0 ? 255 : int(z) >> 8;
    vec4 p = texelFetch(palette, ivec2(i, u.row), 0);
    bool soft = mode == 3 || mode == 7 || (mode == 4 && gl_FragCoord.x >= u.size.x * 0.5);
    if (soft) {
        // how much of the blur by depth: between the palette's entries too, not in the 256 steps of Z >> 8
        vec4 next = texelFetch(palette, ivec2(min(i + 1, 255), u.row), 0);
        p = mix(p, next, z > 65535.0 ? 0.0 : fract(z / 256.0));
        float a = min(p.a * 255.0 / 128.0, 1.0);
        if (skip && a <= 0.0) discard;      // in focus: none of the blur's nine reads, the pixel as it was
        if ((u.mode & 64) != 0 && a <= 0.0) discard;    // (D1: the across image is made only near blurred pixels; at a 0 the blend leaves it)
        o_col = vec4((mode == 7 ? dof_line(vec2(0.0, 1.0), 1.41421 * u.scale.y) : soft_buffer()) * a, a);
        return;
    }
    float a = min(p.a * 255.0 / 128.0, 1.0);
    // ... >> 7 + Cd: the GS rounds down, the blender to the nearest
    if (skip && (darken ? a >= 1.0 : a <= 0.0)) discard;        // no fog there, or in focus: the pixel as it was
    vec3 cs = mode == 0 ? p.rgb : half_buffer();
    o_col = vec4(max(cs * a - 0.49 / 255.0, vec3(0.0)), a);
}
