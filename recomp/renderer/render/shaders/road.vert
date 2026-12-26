#version 460
#extension GL_GOOGLE_include_directive : require
// A road: its light is in the vertices, and the sun's shine is added in the shape of a second picture.
#include "view.glsl"
#include "draw_in.glsl"
#include "surface.glsl"
// The game looks for the road's shine from a place behind the camera and over it, metres: the bright part lies nearer to the car.
const float kShineBehind = 10.0, kShineAbove = 4.0;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) out float v_gloss;
layout(location = 3) flat out uvec2 v_textures;
layout(location = 4) flat out float v_cut;
layout(location = 5) flat out uint v_levels;                 // own_level.glsl
void main()
{
    v_levels = a_levels;
    vec3 at = place();
    gl_Position = clip_place(at);
    v_uv = a_uv + d_more.xy;
    v_color = a_color * d_tint;
    v_textures = uvec2(d_ids.x & 0xffffu, d_ids.x >> 16);
    v_cut = d_more.z;
    Surface s = surface_of(d_ids.z);
    vec3 from_there = at + view.ahead.xyz * kShineBehind - vec3(0.0, 0.0, kShineAbove);
    vec3 r = reflect(normalize(from_there), normal_in_world());
    v_gloss = gloss_of(shine(dot(r, rigs[d_ids.y].direction[0].xyz), s), s);
}
