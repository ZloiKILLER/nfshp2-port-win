#version 460
// One level of a picture out of the one before it: each pixel the middle of four.
layout(push_constant) uniform Push { vec2 texel; } u;                   // one over the size of the level before
layout(set = 0, binding = 0) uniform sampler2D from;
layout(location = 0) out vec4 o_color;
void main() { o_color = textureLod(from, gl_FragCoord.xy * 2.0 * u.texel, 0.0); }
