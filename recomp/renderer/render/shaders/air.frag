#version 460
#extension GL_GOOGLE_include_directive : require
// The air between the camera and what is seen: shade in the corners and fog, in one pass over the picture. SHADE only where the world
// is: a car's pixel gets the fog alone. The blend is: colour + picture x alpha.
layout(constant_id = 0) const bool SHADE = true;
#include "fog.glsl"
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 0, binding = 1) uniform sampler2D ao;
layout(push_constant) uniform Push {
    vec4 fog_color;     // w: how strong the shade is
    vec4 fog_curve;     // fog.glsl
    vec4 line;          // 1 / ahead = depth * x + y; zw: a texel of `ao`
} u;
layout(location = 0) out vec4 o_color;
void main()
{
    float one_over = texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r * u.line.x + u.line.y;
    float fog = fog_cover(one_over, u.fog_curve), left = 1.0 - fog;
    if (SHADE) {
        vec2 at = gl_FragCoord.xy * 0.5 - 1.0, f = fract(at);   // where a texel's four by four window had its middle
        at = (at - f + 1.0) * u.line.zw;
        vec4 lost = textureGather(ao, at, 0), apart = textureGather(ao, at, 1) / one_over - 1.0;
        vec4 w = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y)) + 0.001;
        w /= 1.0 + apart * apart * 4.0e4;
        left *= max(1.0 - u.fog_color.w * dot(lost, w) / dot(w, vec4(1.0)), 0.0);
    }
    o_color = vec4(u.fog_color.rgb * fog, left);
}
