#version 460
// A cloud of smoke drawn into a smaller picture, laid over the view's own (render/small_smoke.h). A texel of it was drawn against the
// depth of one pixel of those it stands for. Where the four round a pixel lie on what the pixel itself shows, the smooth
// mean of them; at an edge the one whose depth is nearest the pixel's own, so the smoke behind a car does not run onto the car. All five are
// asked of the depth as it is now and not of smoke_depth.frag's copy: water drawn since the copy was made has written its own.
const float kSame = 0.1;                    // of the larger: this far apart is one surface
const float kPlane = 0.01;                  // this near to the plane through the four: one too, though it is seen at a flat angle
#ifdef PAGES                                // Direct3D 11 shows one of several clouds as a pile of one
layout(set = 0, binding = 0) uniform sampler2DArray smoke;
#define SMOKE(at) vec3(at, 0.0)
#define SMOKE_TEXEL(at) ivec3(at, 0)
#else
layout(set = 0, binding = 0) uniform sampler2D smoke;
#define SMOKE(at) at
#define SMOKE_TEXEL(at) at
#endif
layout(set = 0, binding = 1) uniform sampler2D depth;
layout(push_constant) uniform Push {
    vec4 look;                              // xy: one over the smoke's size; zw: one over the distance ahead = depth * z + w
    ivec4 last;                             // the last texel of the smoke; the last pixel of the picture
    vec4 part;                              // pixels of the picture to a texel of the smoke, across and down
} u;
layout(location = 0) out vec4 o_color;

ivec2 pixel_of(ivec2 texel) { return ivec2(floor((vec2(texel) + 0.5) * u.part.xy)); }                // as smoke_depth.frag chooses it
float near_at(ivec2 pixel) { return texelFetch(depth, min(pixel, u.last.zw), 0).r * u.look.z + u.look.w; }

void main()
{
    vec2 at = gl_FragCoord.xy / u.part.xy;
    vec4 even = textureLod(smoke, SMOKE(at * u.look.xy), 0.0);
    if (even == vec4(0.0)) discard;         // no smoke round here
    ivec2 corner = ivec2(floor(at - 0.5));
    float here = near_at(ivec2(gl_FragCoord.xy)), best = 1e30, worst = 0.0;
    vec4 around;
    ivec2 pick = corner;
    for (int i = 0; i < 4; ++i) {
        ivec2 texel = clamp(corner + ivec2(i & 1, i >> 1), ivec2(0), u.last.xy);
        around[i] = near_at(pixel_of(texel));
        float off = abs(around[i] - here) / max(max(around[i], here), 1e-9);
        if (off < best) best = off, pick = texel;
        worst = max(worst, off);
    }
    // one over the distance is even over a plane: the four give the pixel's own there
    vec2 first = vec2(pixel_of(corner)), part = (gl_FragCoord.xy - 0.5 - first) / (vec2(pixel_of(corner + 1)) - first);
    float plane = mix(mix(around.x, around.y, part.x), mix(around.z, around.w, part.x), part.y);
    bool one_surface = worst < kSame || abs(plane - here) <= kPlane * max(here, 1e-9);
    o_color = one_surface ? even : texelFetch(smoke, SMOKE_TEXEL(pick), 0);
}
