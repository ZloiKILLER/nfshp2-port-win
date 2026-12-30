#version 460
#extension GL_GOOGLE_include_directive : require
// The finished world picture into the window: smooth edges or a sharper picture, bloom, then the scene's grey and tint.
layout(constant_id = 0) const bool SMOOTH_EDGES = false;        // the picture has the window's size and its weights are at hand
layout(constant_id = 1) const bool SHARPER = false;
layout(push_constant) uniform Push {
    vec4 rt;            // SMOOTH_EDGES: smaa.glsl; SHARPER: xy: to the pixel beside, z: how sharp
    vec4 tint;          // w: how grey
    vec4 light;         // x: how strong the bloom is, y: past_white's top; z: above 0: this is not the last step, what is past white stays as it is
} u;
#include "smaa.glsl"
#define SMAA_INCLUDE_VS 0
#include "smaa/SMAA.hlsl"
#include "past_white.glsl"
#include "sharp.glsl"
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1) uniform sampler2D weights;
layout(set = 0, binding = 2) uniform sampler2D glow;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o_color;
void main()
{
    vec3 c = SMOOTH_EDGES ? SMAANeighborhoodBlendingPS(uv, uv.xyxy + u.rt.xyxy * vec4(1.0, 0.0, 0.0, 1.0), scene, weights).rgb
           : SHARPER      ? sharper(scene, uv, u.rt.xy, u.rt.z)
                          : textureLod(scene, uv, 0.0).rgb;
    bool bright = u.light.y > 1.0;
    if (SHARPER && bright) c += max(textureLod(scene, uv, 0.0).rgb - 1.0, 0.0);              // sharper() knows what lies within white
    if (u.light.x > 0.0) {
        vec3 b = pow(max(textureLod(glow, uv, 0.0).rgb, 0.0), vec3(1.8)) * u.light.x;
        vec3 over = bright ? max(c - 1.0, 0.0) : vec3(0.0);
        c = 1.0 - (1.0 - clamp(b + b, 0.0, 1.0)) * (1.0 - clamp(c, 0.0, 1.0)) + 0.4 * b + over;
    }
    c = mix(c, vec3(c.g), u.tint.w) * u.tint.rgb;
    o_color = vec4(u.light.z > 0.0 ? max(c, 0.0) : past_white(c, u.light.y), 1.0);
}
