#version 460
#extension GL_GOOGLE_include_directive : require
// shadow_cast.vert for a surface with holes in its picture: a rim, a brake disc, a grille.
#include "shadow_cast.glsl"
#include "color_words.glsl"
#ifdef MERGED
vec4 a_color = color_of(color_words_at(vertex_));
vec2 a_uv = uv_at(vertex_);
layout(location = 2) flat out vec2 v_opacity;               // and the cut
layout(location = 3) flat out uint v_number;
#else
layout(location = 2) in uvec4 a_color_shorts;
layout(location = 3) in vec2 a_uv;
#endif
layout(location = 0) out float v_along;
layout(location = 1) out vec3 v_picture;                    // uv; the surface's own alpha
void main()
{
    vec4 p = to_cell * vec4(a_position, 1.0);
    v_along = p.z;
#ifdef MERGED
    v_opacity = vec2(casts[cast_].opacity, casts[cast_].cut);
    v_number = casts[cast_].picture;
#endif
#ifndef MERGED
    vec4 a_color = color_of(words_of(a_color_shorts));
#endif
    v_picture = vec3(a_uv, a_color.a);
    gl_Position = vec4(p.xy, p.w * 0.5, p.w);
}
