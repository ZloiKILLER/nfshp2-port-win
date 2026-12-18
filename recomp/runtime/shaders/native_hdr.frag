#version 450
// HDR (Options > Graphics > Advanced; the user, 2026-12-10, after the release repo's issue #57): the finished picture into the
// window's image, in blit_to_window's one pass, as a display Windows shows in HDR takes it. The race's 3D was made HDR at the end of
// each view (native_bloom.frag, hdr_scene: Hookshot's Expanded, light past white up to the display's peak, written back by sRGB's
// curve continued past 1); the 2D over it and the menus are the game's SDR. Here all of it is made light by that curve, so SDR's
// white lands at the white Windows shows SDR at (its "SDR content brightness"), and the peak is the limit (by luminance, the hue
// kept), as Hookshot's hdr_encode.comp ends. The window's image: scRGB (half floats, linear, 1 = 80 nits) or
// HDR10 (PQ in BT.2020). Each pixel of the box from the picture by a bilinear filter of its own (texelFetch, the picture's edge
// held): pixel for pixel when the box is the picture's size.
// Mode 2, HP2_HDRCOMPARE (the user, 2026-12-10: "emulate an HDR display, I want to see what the feature does"), into an SDR window:
// left of the split the picture as SDR shows it; right of it HDR's light made smaller so the display's peak is SDR's white (the whole
// darker, but what is past white keeps its steps instead of being cut flat); a grey line between.
layout(push_constant) uniform Push {
    vec2 box;           // the box's corner in the window
    vec2 box_size;      // its size
    vec2 src;           // the picture's part shown: its corner
    vec2 src_size;      // and size, in texels
    float scale;        // scRGB: SDR's white / 80; HDR10: SDR's white in nits
    float peak;         // the display's peak over SDR's white
    int mode;           // 0 scRGB, 1 HDR10, 2 the comparison (SDR window)
    float split;        // mode 2: the picture's texel the halves meet at
} u;
layout(set = 0, binding = 0) uniform sampler2D pic;
layout(location = 0) out vec4 o_col;

vec3 fetch(ivec2 p)
{
    const ivec2 lo = ivec2(u.src), hi = ivec2(u.src + u.src_size) - 1;
    return texelFetch(pic, clamp(p, lo, hi), 0).rgb;
}

vec3 pq(vec3 nits)
{
    const vec3 y = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), vec3(78.84375));
}

void main()
{
    const vec2 at = (gl_FragCoord.xy - u.box) * (u.src_size / u.box_size) + u.src - 0.5;
    const ivec2 i = ivec2(floor(at));
    const vec2 f = at - vec2(i);
    const vec3 c = mix(mix(fetch(i), fetch(i + ivec2(1, 0)), f.x), mix(fetch(i + ivec2(0, 1)), fetch(i + ivec2(1, 1)), f.x), f.y);
    vec3 lin = max(mix(c / 12.92, pow((max(c, vec3(0.0)) + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045))), vec3(0.0));
    const float y = dot(lin, vec3(0.2126390059, 0.7151686788, 0.0721923154));
    if (y > u.peak) lin *= u.peak / y;
    if (u.mode == 2) {
        const float line = u.box.x + (u.split - u.src.x) * (u.box_size.x / u.src_size.x);
        if (abs(gl_FragCoord.x - line) < 1.0) o_col = vec4(0.5, 0.5, 0.5, 1.0);
        else if (gl_FragCoord.x < line) o_col = vec4(clamp(c, 0.0, 1.0), 1.0);
        else {
            const vec3 l = lin / u.peak;
            o_col = vec4(mix(l * 12.92, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308))), 1.0);
        }
    } else if (u.mode == 0) {
        o_col = vec4(lin * u.scale, 1.0);
    } else {
        const mat3 to2020 = mat3(0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956);
        o_col = vec4(pq(max(to2020 * lin, vec3(0.0)) * u.scale), 1.0);
    }
}
