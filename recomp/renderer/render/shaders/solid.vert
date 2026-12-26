#version 460
#extension GL_GOOGLE_include_directive : require
// A surface that carries its light in its vertices: nearly all of a track.
#include "view.glsl"
#include "draw_in.glsl"
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) flat out uint v_texture;
layout(location = 3) flat out float v_cut;
layout(location = 4) flat out uint v_levels;                 // own_level.glsl
void main()
{
    v_levels = a_levels;
    gl_Position = clip_place(place());
    v_uv = a_uv + d_more.xy;
    v_color = a_color * d_tint;
    v_texture = d_ids.x & 0xffffu;
    v_cut = d_more.z;
}
