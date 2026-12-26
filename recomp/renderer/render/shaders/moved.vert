#version 460
// A thing that moves by itself, once more: where it is in this picture and where it was in the one before (render/joined.cpp).
layout(push_constant) uniform Push {
    mat4 to_clip;           // as the picture was drawn
    vec4 was_x, was_y, was_w;           // the clip place in the picture before, by rows
    vec4 look;
} u;
layout(location = 0) in vec3 a_position;
layout(location = 0) out vec3 v_was;
void main()
{
    vec4 p = vec4(a_position, 1.0);
    v_was = vec3(dot(u.was_x, p), dot(u.was_y, p), dot(u.was_w, p));
    gl_Position = u.to_clip * p;
}
