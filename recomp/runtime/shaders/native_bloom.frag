#version 450
// Bloom as NFS ProStreet (PC) has it, 1 to 1 (the user, 2026-12-04: "именно 1 в 1 как на прострит"), from its nfs.exe and its
// screeneffect.fx / visualtreatment.fx (work/ref/prostreet-pc/README.md, "Bloom"). Its chain (FUN_004b0630):
//   mode 0  DownScaleForBloom: the picture into an image of half its size, 13 taps in a diamond (|x| + |y| <= 2 of the picture's
//           texels, Gaussian weights of deviation 1, FUN_004b4c30), each the scene's stored value c / (c + k), k = kCompressCoeff = 1,
//           summed and made light again: L = y / max(k - y, 0.01); out = L * 0.5 + L * 2t / (t + 1), t = max(max(L.rgb) - 1, 0)
//   mode 1  TwoPassBlur across, mode 2 down: 15 taps at -7..7 texels of the image read, Gaussian of deviation 1, normalised over
//           -7..8 as its weights' maker does (FUN_004b4e40); half -> quarter across, quarter down into the other, across back
//   mode 3  (4 with HDR on: then HDR's scene below) the visual treatment's bloom on the picture (shader 11, the gradient and the fade colour aside, they are not the bloom):
//           B = pow(bloom, 1.8) * cfBloomScale; screen = 1 - (1 - sat(2B)) (1 - L); out = screen + 0.4 B
// Our picture is the finished colour: the value ProStreet's scene stores for it is c / (c + 1), so the arithmetic is its own. With
// Bloom on the picture is half floats (native_vk.cpp, g_pic_format): what the game's added draws pile up past white stays, and
// there t > 0 as in ProStreet. Less than black (a subtracting draw; the GS would have stopped at 0) is read as 0. The last pass
// writes 0..1, as ProStreet's into its 8-bit back buffer: what comes after (the 2D) finds the GS's range again.
layout(push_constant) uniform Push {
    vec2 src;           // 1 / the size of the image read (a texel)
    vec2 dst;           // 1 / the size of the image written
    int mode;           // 0..3 Bloom's passes (above); 4 its last with HDR's scene (below); 5 HDR's scene alone (Bloom off)
    float scale;        // cfBloomScale: the visual look's BloomIntensity
    float peak;         // HDR: the display's peak over its white (Windows' SDR white)
    float knee;         // HDR: where the highlights start to be expanded (0 to 1 of the picture's white; Hookshot's 0.6)
    float split;        // HDR: the picture's texels left of this stay SDR (HP2_HDRCOMPARE: half and half; else 0)
    float sky;          // HDR: the top of Expanded, over SDR's white (the display's peak if that is lower)
} u;
layout(set = 0, binding = 2) uniform sampler2D scene;      // the post set's copy of the picture (linear, clamped)
layout(set = 1, binding = 0) uniform sampler2D bloom;      // the bloom image read (linear, clamped)
layout(location = 0) out vec4 o_col;

// ---- HDR's scene (Options > Graphics > Advanced > HDR; the user, 2026-12-10, after the release repo's issue #57) --------------
// Hookshot's Expanded (its hdr_encode.comp, mode 0; the user: "Expanded as in Hookshot"), at the end of a view's 3D, before its 2D
// (native.cpp, bloom_end), so the HUD and the menus stay at the white Windows shows SDR at. The game's picture is SDR and sRGB's:
// below the knee its light as it is, at SDR's white; past it the light rises with the square of how far it is past it, to the top
// at the picture's white; last the top is the limit (by luminance, the hue kept). The top is not the display's peak, as Hookshot's
// is, but u.sky, about two and a quarter of SDR's white (the user, 2026-12-11, having seen the lights' version: "back to the one
// before, held as that one held the sun's glow and the sky"); the display's peak if that is lower. Written back by sRGB's curve,
// continued past 1, so the 2D is laid over it as the GS lays it; the window (native_hdr.frag) makes it light again.
const vec3 kLuminance = vec3(0.2126390059, 0.7151686788, 0.0721923154);

vec3 srgb_to_linear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045))); }
vec3 linear_to_srgb(vec3 l) { return mix(l * 12.92, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308))); }

vec3 hdr_scene(vec3 c)
{
    const float top = max(min(u.sky, u.peak), 1.0);
    vec3 lin = srgb_to_linear(clamp(c, 0.0, 1.0));
    const float y = dot(lin, kLuminance);
    const float over = clamp((y - u.knee) / max(1.0 - u.knee, 1e-3), 0.0, 1.0);
    lin *= 1.0 + (top - 1.0) * over * over;
    const float yl = dot(lin, kLuminance);
    if (yl > top) lin *= top / yl;
    return linear_to_srgb(max(lin, vec3(0.0)));
}

void main()
{
    const vec2 uv = gl_FragCoord.xy * u.dst;
    if (u.mode == 0) {
        vec3 y = vec3(0.0);
        float total = 0.0;
        for (int x = -2; x <= 2; x++)
            for (int v = -2; v <= 2; v++) {
                if (abs(x) + abs(v) > 2) continue;
                const float w = exp(-float(x * x + v * v) * 0.5);
                const vec3 c = max(textureLod(scene, uv + vec2(x, v) * u.src, 0.0).rgb, vec3(0.0));
                y += w * (c / (c + 1.0));
                total += w;
            }
        y /= total;
        const vec3 l = y / max(1.0 - y, vec3(0.01));
        const float t = max(max(max(l.r, l.g), l.b) - 1.0, 0.0);
        o_col = vec4(l * 0.5 + l * (2.0 * t / (t + 1.0)), 0.0);
    } else if (u.mode <= 2) {
        const vec2 step = u.mode == 1 ? vec2(u.src.x, 0.0) : vec2(0.0, u.src.y);
        vec4 s = vec4(0.0);
        float total = exp(-32.0);           // the 16th weight (+8), made but never sampled (the shader reads 15)
        for (int i = -7; i <= 7; i++) {
            const float w = exp(-float(i * i) * 0.5);
            s += w * textureLod(bloom, uv + float(i) * step, 0.0);
            total += w;
        }
        o_col = s / total;
    } else if (u.mode == 5) {
        const vec4 c = texelFetch(scene, ivec2(gl_FragCoord.xy), 0);
        o_col = vec4(gl_FragCoord.x < u.split ? c.rgb : hdr_scene(c.rgb), c.a);
    } else {
        // mode 4, HDR: the same, then HDR's scene (Expanded reads the picture up to its white, as mode 3 leaves it)
        const vec4 c = texelFetch(scene, ivec2(gl_FragCoord.xy), 0);
        const vec3 b = pow(max(textureLod(bloom, uv, 0.0).rgb, vec3(0.0)), vec3(1.8)) * u.scale;
        const vec3 l = clamp(c.rgb, 0.0, 1.0);
        const vec3 screen = 1.0 - (1.0 - clamp(b + b, 0.0, 1.0)) * (1.0 - l);
        if (u.mode == 4 && gl_FragCoord.x >= u.split) o_col = vec4(hdr_scene(screen + 0.4 * b), c.a);
        else o_col = vec4(clamp(screen + 0.4 * b, 0.0, 1.0), c.a);
    }
}
