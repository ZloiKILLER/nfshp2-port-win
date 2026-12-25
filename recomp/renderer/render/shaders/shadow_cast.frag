#version 460
// x: how much of the light the object keeps off on this ray, 1 or, glass, less. y: how far along the ray its farthest part is, times
// that; the blend keeps the largest of each, so glass counts where there is nothing else.
layout(location = 0) in float v_along;
#ifdef MERGED
layout(location = 1) flat in float v_opacity;
#else
layout(push_constant) uniform Push { layout(offset = 64) float opacity; } u;
#define v_opacity u.opacity
#endif
layout(location = 0) out vec2 o_shade;
void main() { o_shade = vec2(1.0, clamp(v_along, 0.0, 1.0)) * v_opacity; }
