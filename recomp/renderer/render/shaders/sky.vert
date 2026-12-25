#version 460
#extension GL_GOOGLE_include_directive : require
// The sky: at the far end of the depth, whatever its size.
#include "view.glsl"
#include "draw_in.glsl"
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) flat out uint v_texture;
void main()
{
    gl_Position = view.to_clip * vec4(place(), 1.0);
    gl_Position.z = 0.0;
    v_uv = a_uv + d_more.xy;
    v_color = a_color * d_tint;
    v_texture = d_ids.x & 0xffffu;
}
