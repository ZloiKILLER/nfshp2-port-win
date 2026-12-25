#version 460
// The box a picture on the ground reaches (render/records.h, GroundShadeRecord).
layout(location = 0) in vec4 a_clip;
layout(location = 1) in vec4 s_row0;            // from the picture (pixel, depth) to the box, 0..1: u, v, height; each times w
layout(location = 2) in vec4 s_row1;
layout(location = 3) in vec4 s_row2;
layout(location = 4) in vec4 s_row3;            // that w
layout(location = 5) in vec4 s_look;            // strength; up to which height it is whole, and from which one down
layout(location = 6) in uint s_texture;
layout(location = 0) flat out vec4 v_rows[4];
layout(location = 4) flat out vec4 v_look;
layout(location = 5) flat out uint v_texture;
void main()
{
    gl_Position = a_clip;
    v_rows[0] = s_row0;
    v_rows[1] = s_row1;
    v_rows[2] = s_row2;
    v_rows[3] = s_row3;
    v_look = s_look;
    v_texture = s_texture;
}
