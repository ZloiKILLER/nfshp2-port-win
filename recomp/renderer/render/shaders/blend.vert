#version 460
#extension GL_GOOGLE_include_directive : require
// See-through surfaces of the world, and what lies on another surface.
#include "view.glsl"
#include "draw_in.glsl"
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) flat out uint v_texture;
layout(location = 3) flat out vec3 v_kind;      // alpha_cut; 1: covers what is behind, 0: is added to it; 1: fogged
layout(location = 4) flat out uint v_levels;                 // own_level.glsl
layout(location = 5) flat out uint v_source;                 // radiance.glsl
void main()
{
    v_levels = a_levels;
    v_source = light_source();
    gl_Position = clip_place(place());
    v_uv = a_uv + d_more.xy;
    v_color = a_color * d_tint;
    v_texture = d_ids.x & 0xffffu;
    v_kind = vec3(d_more.z, (d_ids.w & kCovers) != 0u ? 1.0 : 0.0, 1.0);
}
