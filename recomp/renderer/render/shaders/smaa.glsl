// SMAA (smaa/SMAA.hlsl, licence beside it) by its GLSL path. rt: one over the picture's size, and the size. SMAA_LOOK: its
// threshold, steps along an edge, steps along a diagonal ("high" 0.1, 16, 8; "ultra" 0.05, 32, 16).
#ifndef SMAA_LOOK
#define SMAA_LOOK vec3(0.1, 16.0, 8.0)
#endif
#define SMAA_RT_METRICS u.rt
#define SMAA_GLSL_4 1
#define SMAA_THRESHOLD SMAA_LOOK.x
#define SMAA_MAX_SEARCH_STEPS SMAA_LOOK.y
#define SMAA_MAX_SEARCH_STEPS_DIAG SMAA_LOOK.z
#define SMAA_CORNER_ROUNDING 25
