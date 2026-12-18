#version 450
// the working build's Optimized (work/smoke, 2026-12-02): a run of the soft sprites, drawn into the smoke's image at 1 / 2 or
// 1 / 4 of the picture (native.frag's SOFT_SCALE), laid over the picture. The image has the run's colour, already multiplied by its
// alpha, and what of the picture behind still shows: the blend makes the colour + the picture times that.
// By the depth (the user's "5 for the reduced ones", 2026-12-02): a texel of the image stands for S x S pixels and was drawn against
// the depth at their middle (soft_at). Where the four texels round a pixel lie on what the pixel itself shows (their depths and its
// own within a tenth of each other), the linear filter between them, as before; where not (a car's edge against the road behind it),
// the one whose depth is nearest the pixel's own, so the smoke behind a car does not run onto the car's edge and the other way round.
layout(push_constant) uniform Push {
    vec4 k;             // xy: a pixel of the picture to the image's coordinates; zw: the furthest the run drew, its last texel's middle
    vec4 m;             // x: the scale (2 or 4); y, z: the run's size in texels
} u;
layout(set = 0, binding = 0) uniform sampler2D smoke;
layout(set = 1, binding = 0) uniform sampler2D depth;   // the copy of the picture's depth the run was drawn against
layout(location = 0) out vec4 o_col;

const float SAME = 0.1;     // depths within this share of each other: one surface
const float PLANE = 0.01;   // this pixel's depth within this share of the plane through the four: one surface

void main()
{
    vec4 lin = texture(smoke, min(gl_FragCoord.xy * u.k.xy, u.k.zw));
    if (lin == vec4(0.0, 0.0, 0.0, 1.0)) discard;      // no smoke round this pixel: the picture as it is
    const int S = int(u.m.x + 0.5);
    const ivec2 last = ivec2(u.m.yz + 0.5) - 1;
    vec2 pos = gl_FragCoord.xy / float(S) - 0.5;
    ivec2 t0 = ivec2(floor(pos));
    ivec2 t[4] = ivec2[4](clamp(t0, ivec2(0), last), clamp(t0 + ivec2(1, 0), ivec2(0), last),
                          clamp(t0 + ivec2(0, 1), ivec2(0), last), clamp(t0 + ivec2(1, 1), ivec2(0), last));
    float here = texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r;
    float best = 1.0e30, worst = 0.0;
    int pick = 0;
    float d[4];
    for (int i = 0; i < 4; i++) {
        d[i] = texelFetch(depth, t[i] * S + S / 2, 0).r;
        float off = abs(d[i] - here) / max(max(d[i], here), 1.0e-7);
        if (off < best) best = off, pick = i;
        worst = max(worst, off);
    }
    // One plane under the four (the user's "ripple far off on Optimized", 2026-12-02): the road far ahead seen at a glancing angle
    // has depths a tenth or more apart from one texel to the next, so it went by the nearest texel, a block of S x S, and the blocks
    // shimmered as the car moved. On a plane the depth goes linearly across the screen, so the four depths, taken at their pixels'
    // middles, give this pixel's own: where they do (to 1 %), it is one surface, and the linear filter is right there too.
    vec2 g = (gl_FragCoord.xy - (vec2(t0 * S + S / 2) + 0.5)) / float(S);
    float plane = mix(mix(d[0], d[1], g.x), mix(d[2], d[3], g.x), g.y);
    bool flat_here = t0 == t[0] && t0 + ivec2(1) == t[3] && abs(plane - here) <= PLANE * max(here, 1.0e-7);
    o_col = worst < SAME || flat_here ? lin : texelFetch(smoke, t[pick], 0);
}
