#version 460
// How many pixels a thing has come since the picture before, where it is what the finished picture shows.
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(push_constant) uniform Push {
    mat4 to_clip;
    vec4 was_x, was_y, was_w;
    vec4 look;              // xy: how far this picture is off its pixels' middles; z: where the slice of the depth it lies in begins
} u;
layout(location = 0) in vec3 v_was;
layout(location = 0) out vec2 o_way;
const float kSame = 0.01;                               // of the distance: the layers that lie on one another
const float kStill = 1.0 / 1024.0;                      // something that moves by itself, and does not now
void main()
{
    float shown = texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r - u.look.z, here = gl_FragCoord.z - u.look.z;
    if (abs(shown - here) > kSame * here) discard;
    vec2 was = (v_was.xy / v_was.z * 0.5 + 0.5) * vec2(textureSize(depth, 0));
    o_way = v_was.z > 0.0 ? gl_FragCoord.xy - u.look.xy - was : vec2(1.0e4);
    if (abs(o_way.x) + abs(o_way.y) < kStill) o_way.x = kStill;
}
