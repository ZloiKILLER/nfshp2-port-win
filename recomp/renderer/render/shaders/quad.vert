#version 460
// Menus, HUD, letters: pixels of the window (render/records.h, QuadVertex).
layout(push_constant) uniform Push { vec4 window; } u;           // xy: 2 over the size of the part shown, zw: where it begins
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec3 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in uvec2 a_texture;        // the picture; 1: covers what is behind, 0: is added to it; 2: its alpha may be more than 1. Above the lowest eight bits: where its alpha is cut, of 255
layout(location = 4) in vec4 a_cell;            // of the picture, low and high: nothing past it is taken in
layout(location = 5) in vec2 a_mask_uv;
layout(location = 6) in uint a_mask;            // a picture; quad.frag: none
layout(location = 0) out vec3 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) flat out uvec2 v_texture;
layout(location = 3) flat out vec4 v_cell;
layout(location = 4) out vec2 v_mask_uv;
layout(location = 5) flat out uint v_mask;
void main()
{
    gl_Position = vec4(a_position * u.window.xy - u.window.zw, 0.0, 1.0);
    v_uv = a_uv;
    v_color = a_color;
    v_texture = a_texture;
    v_cell = a_cell;
    v_mask_uv = a_mask_uv;
    v_mask = a_mask;
}
