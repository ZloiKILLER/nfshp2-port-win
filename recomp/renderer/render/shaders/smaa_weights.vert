#version 460
#extension GL_GOOGLE_include_directive : require
layout(push_constant) uniform Push { vec4 rt; vec4 look; } u;
#define SMAA_LOOK u.look
#include "smaa.glsl"
#define SMAA_INCLUDE_PS 0
#include "smaa/SMAA.hlsl"
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec2 v_pixel;
layout(location = 2) out vec4 v_offsets[3];
void main()
{
    v_uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(v_uv * 2.0 - 1.0, 0.0, 1.0);
    SMAABlendingWeightCalculationVS(v_uv, v_pixel, v_offsets);
}
