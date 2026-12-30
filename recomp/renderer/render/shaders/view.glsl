// What all things of one view share (render/records.h, ViewData). Places are given from the eye, so far from the middle of the world
// nothing trembles.
layout(set = 1, binding = 0, std140) uniform ViewData {
    mat4 to_clip;           // from the eye, axes of the world
    vec4 right, down, ahead;            // the camera's axes in the world. right.w: the fraction between two world steps
    vec4 eye;               // its place in the world. w: the scene's clock, seconds
    vec4 fog_color;
    vec4 fog_curve;         // fog.glsl
    vec4 depth_line;        // one over the distance ahead = depth * x + y; and back: z, w
    vec4 picture;           // width, height, and one over them
    vec4 spread;            // tangents of the half angles across and up; z: how much of glossy paint only mirrors (chrome); w: own_level.glsl, 0: the card finds the levels
    vec4 around_right, around_down, around_ahead;       // the axes that a place in the round picture of the surroundings goes by (around.glsl)
    vec4 cube_right, cube_down, cube_ahead;             // the same ones as the cube of the surroundings has them. cube_right.w: ways.glsl
    vec4 layer;             // render/frame.h, LayerStep: part, flat, least
    vec4 smoke;             // render/small_smoke.h, SmokeGrid: pixels of the picture to a texel of the small smoke, across and down
    vec4 looks;             // render/view_math.h, ViewMath: of joined pictures, pixels off the middle, and the picture's number
    vec4 past_white;        // radiance.glsl
} view;

float depth_of(float one_over_ahead) { return one_over_ahead * view.depth_line.z + view.depth_line.w; }
float layer_depth(vec4 clip, float layer) { return clip.z + layer * (clip.z * view.layer.x + clip.w * view.layer.y); }      // of a place in the clip space, not divided yet
