#version 460
#extension GL_GOOGLE_include_directive : require
// The light an object in a tunnel takes from the places round it. Each lamp gives a place its light by how far it is and how the place
// faces it, the object hides a part of that (the lamp's cell of the shadow map, read as shadow_box.frag reads it), and the place is
// darker by all it lost over all it had, the walls' light with it: the shadows of several lamps lie over each other as light does.
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 0, binding = 1) uniform sampler2D map;
struct Lamp { vec4 place, ends, across, cell, along; };
struct Block { vec4 rows[4]; vec4 head, eye; Lamp lamps[4]; };   // render/records.h, LampBlock
layout(std430, set = 0, binding = 2) readonly buffer Blocks { Block all[]; };
layout(location = 0) flat in uint v_block;
layout(location = 0) out vec4 o_color;

const float kWalls = 0.0165;                    // the light off a tunnel's walls, on the scale of a lamp's: one over the square of metres
const float kNear = 8.0, kFar = 20.0;           // metres: all of a lamp's light, none of it
const float kWide = 0.4;                        // metres: a lamp's size, the soft edge
const float kReach = 12.0;                      // metres past the object: its shadow has faded out (shadows.cpp, kLampReach)

vec3 place_at(ivec2 pixel)
{
    vec4 p = vec4(vec2(pixel) + 0.5, texelFetch(depth, clamp(pixel, ivec2(0), textureSize(depth, 0) - 1), 0).r, 1.0);
    return vec3(dot(all[v_block].rows[0], p), dot(all[v_block].rows[1], p), dot(all[v_block].rows[2], p)) / dot(all[v_block].rows[3], p);
}

#include "shadow.glsl"

float hidden(Lamp l, vec3 at, float softness, float last)
{
    vec3 axis = -normalize(l.place.xyz), from = at - l.place.xyz;
    float w = dot(from, axis), along = w - l.along.x;
    if (along <= 0.0) return 0.0;
    vec2 uv = vec2(dot(from, l.across.xyz), dot(from, cross(axis, l.across.xyz))) * (0.5 / (w * l.across.w)) + 0.5;
    if (any(greaterThan(abs(uv - 0.5), vec2(0.5)))) return 0.0;
    vec2 where = l.cell.xy + uv * l.cell.z;
    vec2 wide = textureLod(map, where, last).rg;
    if (wide.x <= 0.0) return 0.0;
    float gap = max(along - wide.y / wide.x * l.along.y, 0.0);
    float edge = 0.5 * kWide * gap / max(w - gap, 0.1);         // metres, either way of the outline
    float level = min(log2(max(edge * softness * l.cell.w / (2.0 * l.across.w * w), 1.0)), last);
    return shade_behind(where, level, along, l.along.y, false) * (1.0 - smoothstep(kReach - 3.0, kReach, along - l.along.y)) * (1.0 - smoothstep(-0.3, 0.3, dot(l.ends.xyz, at) - l.ends.w));
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec3 at = place_at(pixel);
    vec4 head = all[v_block].head;
    int count = min(int(head.x), 4);
    float parts[4];
    float any_hidden = 0.0;
    for (int i = 0; i < count; ++i) {
        parts[i] = hidden(all[v_block].lamps[i], at, head.z, head.w);
        any_hidden += parts[i];
    }
    if (any_hidden <= 0.0) discard;
    vec3 n = way_up(pixel, at, all[v_block].eye.xyz);
    float lost = 0.0, whole = kWalls;
    for (int i = 0; i < count; ++i) {
        Lamp l = all[v_block].lamps[i];
        vec3 to = l.place.xyz - at;
        float away = length(to);
        float facing = n == vec3(0.0) ? 1.0 : smoothstep(0.0, 0.15, dot(n, to) / max(away, 1e-6));
        float light = l.place.w * (1.0 - smoothstep(kNear, kFar, away)) / max(away * away, 9.0) * facing;
        whole += light;
        lost += light * parts[i];
    }
    float a = head.y * lost / whole;
    if (a <= 0.0) discard;
    o_color = vec4(0.0, 0.0, 0.0, a);
}
