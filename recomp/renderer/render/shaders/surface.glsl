// A lit surface's answer to light (world/material.h, SurfaceLight): per vertex.
struct Surface {
    vec4 diffuse;           // w: vertex_colour_mix; below 0: the vertices carry the light
    vec4 specular;          // w: 1: the reflection goes by the gloss map
    vec4 shine;             // power, strength (of the gloss where there is a gloss map), then, where the reflection goes by it: gloss_low,
                            // gloss_high; else how strong the reflection is looking straight at the surface and looking along it
};
struct Rig {                // world::LightRig
    vec4 direction[3];
    vec4 color[3];
    vec4 ambient;           // w: nothing
};
layout(set = 1, binding = 1, std430) readonly buffer Rigs { Rig rigs[]; };
layout(set = 1, binding = 2, std430) readonly buffer Surfaces { Surface surfaces[]; };
layout(set = 1, binding = 3, std430) readonly buffer StepSurfaces { Surface step_surfaces[]; };      // paint chosen by a look

Surface surface_of(uint id) { uint number = bitfieldExtract(id, 0, int(kLightShift)); return (id & 0x80000000u) != 0u ? step_surfaces[number] : surfaces[number]; }

// Turned as the thing is, not stretched as it is (a dashboard, 0.9 by 1.7 by 1.7): the game lights it before it is stretched, and
// core::turn_of turns the light the same way.
vec3 normal_in_world()
{
    vec3 stretch = d_row0.xyz * d_row0.xyz + d_row1.xyz * d_row1.xyz + d_row2.xyz * d_row2.xyz;         // squared
    vec3 n = (a_normal.xyz * 2.0 - 1.0) * inversesqrt(max(stretch, vec3(1e-12)));
    n = vec3(dot(d_row0.xyz, n), dot(d_row1.xyz, n), dot(d_row2.xyz, n));
    return n * (a_normal.w / max(length(n), 1e-6));
}

// core::quick_power (core/math.h): the power the game's highlights are made with. They are narrower than a true power's.
float quick_power(float x, float power, float most)
{
    if (most <= 0.0) return 0.0;
    return intBitsToFloat(max(floatBitsToInt(most) + int(power * float(floatBitsToInt(x) - floatBitsToInt(1.0))), 0));
}
// One over the length of v as the game takes it, by the same bits: 0.94 to 1 of it, by what the length is.
float quick_root(vec3 v) { return quick_power(dot(v, v), -0.5, 0.94049835); }
// How much of a light comes back to the eye: up to the material's strength, which may be far over 1. The mirrored direction the game
// takes for it is a little short, by a root as quick as the power: 0.94 to 1 of its length by the distance, 0.978 in the middle.
const float kMirroredLength = 0.978;
float shine(float along, Surface s) { return quick_power(max(along * kMirroredLength, 0.1), s.shine.x, s.shine.y); }
// How strong the reflection or the road's shine is, by the shine of the first light. Over 1 near the light's own mirror image.
float gloss_of(float shine, Surface s) { return clamp(mix(s.shine.z, s.shine.w, shine), 0.0, 2.0); }
