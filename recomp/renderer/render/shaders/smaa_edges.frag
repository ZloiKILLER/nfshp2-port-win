#version 460
#extension GL_GOOGLE_include_directive : require
// Smooth edges, first step: where they are, by brightness.
layout(push_constant) uniform Push { vec4 rt; vec4 look; } u;
#define SMAA_LOOK u.look
#include "smaa.glsl"
#define SMAA_INCLUDE_VS 0
#include "smaa/SMAA.hlsl"
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_offsets[3];
layout(location = 0) out vec2 o_edges;
void main() { o_edges = SMAALumaEdgeDetectionPS(v_uv, v_offsets, scene); }
