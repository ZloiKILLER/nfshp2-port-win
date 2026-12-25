#version 460
#extension GL_GOOGLE_include_directive : require
// Smooth edges, second step: how much of its neighbours each pixel on an edge takes.
layout(push_constant) uniform Push { vec4 rt; vec4 look; } u;
#define SMAA_LOOK u.look
#include "smaa.glsl"
#define SMAA_INCLUDE_VS 0
#include "smaa/SMAA.hlsl"
layout(set = 0, binding = 0) uniform sampler2D edges;
layout(set = 0, binding = 1) uniform sampler2D area;
layout(set = 0, binding = 2) uniform sampler2D search;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec2 v_pixel;
layout(location = 2) in vec4 v_offsets[3];
layout(location = 0) out vec4 o_weights;
void main()
{
    if (all(equal(texelFetch(edges, ivec2(gl_FragCoord.xy), 0).rg, vec2(0.0)))) discard;
    o_weights = SMAABlendingWeightCalculationPS(v_uv, v_pixel, v_offsets, edges, area, search, vec4(0.0));
}
