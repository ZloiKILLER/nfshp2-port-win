#version 460
// The depth a texel of the smaller smoke is drawn against (render/small_smoke.h): that of one pixel of those it stands for. Every square of
// smoke asks it again; here the texels beside each other lie beside each other, in the picture they are pixels apart.
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(push_constant) uniform Push {
    vec2 part;                              // pixels of the picture to a texel, across and down
    ivec2 last;                             // the last pixel of the picture
} u;
layout(location = 0) out float o_depth;
void main() { o_depth = texelFetch(depth, min(ivec2(gl_FragCoord.xy * u.part), u.last), 0).r; }
