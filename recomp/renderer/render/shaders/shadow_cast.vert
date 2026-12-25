#version 460
#extension GL_GOOGLE_include_directive : require
// An object as its light sees it, into its cell of the shadow map.
#include "shadow_cast.glsl"
layout(location = 0) out float v_along;
#ifdef MERGED
layout(location = 1) flat out float v_opacity;
#endif
void main()
{
    vec4 p = to_cell * vec4(a_position, 1.0);
    v_along = p.z;
#ifdef MERGED
    v_opacity = casts[cast_].opacity;
#endif
    gl_Position = vec4(p.xy, p.w * 0.5, p.w);
}
