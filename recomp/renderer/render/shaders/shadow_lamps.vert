#version 460
// The space round an object in a tunnel that its lamps' shadows can fall in (shadows.cpp, lay_lamps).
layout(location = 0) in vec4 a_clip;
layout(location = 0) flat out uint v_block;
void main()
{
    gl_Position = a_clip;
    v_block = gl_InstanceIndex;
}
