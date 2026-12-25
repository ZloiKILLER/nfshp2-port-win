#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// A picture laid on whatever ground lies in its box: the soft shade under a car.
#include "textures.glsl"
layout(set = 1, binding = 5) uniform sampler2D depth;
layout(location = 0) flat in vec4 v_rows[4];
layout(location = 4) flat in vec4 v_look;
layout(location = 5) flat in uint v_texture;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 p = vec4(gl_FragCoord.xy, texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r, 1.0);
    vec3 at = vec3(dot(v_rows[0], p), dot(v_rows[1], p), dot(v_rows[2], p)) / dot(v_rows[3], p);
    if (any(greaterThan(abs(at - 0.5), vec3(0.5)))) discard;
    vec4 t = picture_whole(v_texture, at.xy);       // it lies close to the eye or is a few pixels
    float a = min(t.a * v_look.x, 1.0) * (1.0 - smoothstep(v_look.y, 1.0, at.z)) * smoothstep(0.0, v_look.z, at.z);
    o_color = vec4(t.rgb * a, a);
}
