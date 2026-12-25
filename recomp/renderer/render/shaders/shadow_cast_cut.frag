#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// shadow_cast.frag where the light comes through the holes.
#include "textures.glsl"
#ifdef MERGED
layout(location = 2) flat in vec2 v_opacity;
layout(location = 3) flat in uint v_number;
#else
layout(push_constant) uniform Push { layout(offset = 64) float opacity; float cut; uint number; } u;
#define v_opacity vec2(u.opacity, u.cut)
#define v_number u.number
#endif
layout(location = 0) in float v_along;
layout(location = 1) in vec3 v_picture;
layout(location = 0) out vec2 o_shade;
void main()
{
    if (picture(v_number, v_picture.xy).a * v_picture.z < v_opacity.y) discard;
    o_shade = vec2(1.0, clamp(v_along, 0.0, 1.0)) * v_opacity.x;
}
