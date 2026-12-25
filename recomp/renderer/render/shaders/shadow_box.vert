#version 460
// The space an object's shadow can fall in: its shape as the light sees it, drawn out behind it (render/records.h, ShadowRecord).
layout(location = 0) in vec4 a_clip;
layout(location = 1) in vec4 s_row0;            // from the picture (pixel, depth) to the place about the object's middle, along the cell's two
layout(location = 2) in vec4 s_row1;            // axes and the light's, times the fourth
layout(location = 3) in vec4 s_row2;
layout(location = 4) in vec4 s_row3;
layout(location = 5) in vec4 s_cell;            // corner and size in the map; how much of the cell a metre is, times the distance from the light
layout(location = 6) in vec4 s_depth;           // where the object begins; its depth; where its shadow has faded out; from the light to the middle
layout(location = 7) in vec4 s_look;            // strength; the soft edge: texels a metre of gap, at most; the map's last level, below 0: read it at half the places
layout(location = 0) flat out vec4 v_rows[4];
layout(location = 4) flat out vec4 v_cell;
layout(location = 5) flat out vec4 v_depth;
layout(location = 6) flat out vec4 v_look;
void main()
{
    gl_Position = a_clip;
    v_rows[0] = s_row0;
    v_rows[1] = s_row1;
    v_rows[2] = s_row2;
    v_rows[3] = s_row3;
    v_cell = s_cell;
    v_depth = s_depth;
    v_look = s_look;
}
