#version 450
// Ambient Occlusion, laid over the picture (native_ao.frag made it at every second pixel): sixteen taps of it about the pixel, each
// counted by how near its own depth is to this pixel's, so the shade of a wall does not run onto the car in front of it. Darkens.
layout(push_constant) uniform Push {
    mat4 to;
    vec4 rect;          // y the strength, z how many of the picture's pixels a pixel of the image is
    vec4 colour;
    vec4 view;
    float mode, texel, low, high;       // low 1: four taps (the working build's half-size car shadows, native_vk.cpp draw_fx)
} u;
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 1, binding = 0) uniform sampler2D tex;
layout(location = 0) out vec4 o_col;

void main()
{
    ivec2 last = textureSize(depth, 0) - 1, most = textureSize(tex, 0) - 1;
    // the image's pixels this view made (native_ao.frag's viewport is the view at 1 / rect.z): the other player's half is not read
    ivec2 lo = max(ivec2(ceil(u.view.xy / u.rect.z - 0.5)), ivec2(0));
    ivec2 hi = min(ivec2(floor((u.view.xy + u.view.zw) / u.rect.z - 0.5)), most);
    hi = max(hi, lo);
    float d0 = 0.0;
    // The working build's car shadows at half size (Shadows: Optimized, 2026-12-02, the user's "делай разбивку с 4 выборками"): the
    // four of the image about the pixel, each counted by how near it is (the image's pixel q stands for the picture's 2q + 1) and by
    // how near its depth is to this pixel's, as below; where none is the same surface, the one whose depth is nearest
    if (u.low > 0.5) {
        vec2 pos = (gl_FragCoord.xy - 0.5 * u.rect.z - 0.5) / u.rect.z;     // the image pixel q is the picture pixel q z + z / 2
        ivec2 q0 = ivec2(floor(pos));
        vec2 f = pos - vec2(q0);
        // The four first (2026-12-02, the user's word: the laying on cost more than the shadows themselves, 1.7-2.4 ms): most of the
        // cars' common box has no shadow, and where all four are 0 the sum is 0 and the pixel was dropped below all the same, after
        // five depths. Now before any: the same pixels drawn, the same values.
        vec4 v4;
        for (int k = 0; k < 4; k++) v4[k] = texelFetch(tex, clamp(q0 + ivec2(k & 1, k >> 1), lo, hi), 0).r;
        if (max(max(v4.x, v4.y), max(v4.z, v4.w)) <= 0.0) discard;
        d0 = texelFetch(depth, clamp(ivec2(gl_FragCoord.xy), ivec2(0), last), 0).r;
        if (d0 <= 0.0) discard;             // nothing was drawn there
        float sum4 = 0.0, w4 = 0.0, best = 1.0e30, best_v = 0.0;
        for (int k = 0; k < 4; k++) {
            ivec2 o = ivec2(k & 1, k >> 1);
            ivec2 q = clamp(q0 + o, lo, hi);
            float d = texelFetch(depth, clamp(ivec2((vec2(q) + 0.5) * u.rect.z), ivec2(0), last), 0).r;
            float apart = abs(d - d0) / max(d0, 1.0e-7);
            float v = v4[k];
            float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) / (1.0 + apart * apart * 4.0e4);
            sum4 += w * v;
            w4 += w;
            if (apart < best) best = apart, best_v = v;
        }
        float a4 = (w4 > 1.0e-4 ? sum4 / w4 : best_v) * u.rect.y;
        if (a4 <= 0.004) discard;
        o_col = vec4(0.0, 0.0, 0.0, a4);
        if (u.texel > 0.5) o_col = vec4(vec3(0.15, 0.35, 1.0) * a4, a4);
        return;
    }
    d0 = texelFetch(depth, clamp(ivec2(gl_FragCoord.xy), ivec2(0), last), 0).r;
    if (d0 <= 0.0) discard;                 // nothing was drawn there
    ivec2 base = ivec2(floor(gl_FragCoord.xy / u.rect.z - 0.5)) - 1;
    float sum = 0.0, weights = 0.0;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            ivec2 q = clamp(base + ivec2(i, j), lo, hi);
            float d = texelFetch(depth, clamp(ivec2((vec2(q) + 0.5) * u.rect.z), ivec2(0), last), 0).r;
            float apart = abs(d - d0) / max(d0, 1.0e-7);        // the depth goes by one over the distance: half a percent apart is another surface
            float w = 1.0 / (1.0 + apart * apart * 4.0e4);
            // the taps counted 1, 3, 3, 1 each way, not alike (alike till 2026-11-25): the image's pixels fade in and out of the
            // window instead of stepping in and out of it, and the blocks go
            w *= float((i == 1 || i == 2 ? 3 : 1) * (j == 1 || j == 2 ? 3 : 1));
            sum += w * texelFetch(tex, q, 0).r;
            weights += w;
        }
    float a = weights > 0.0 ? sum / weights * u.rect.y : 0.0;
    if (a <= 0.004) discard;
    o_col = vec4(0.0, 0.0, 0.0, a);
    if (u.texel > 0.5) o_col = vec4(vec3(0.15, 0.35, 1.0) * a, a);     // HP2_SHADOWDEBUG: blue, as strong as it is
}
