#version 460
#extension GL_GOOGLE_include_directive : require
// One object's shadow over what lies behind it. The map's smaller levels are its blurred outline: how blurred is chosen by how far the
// object is above the place, so one picture read a few times makes the soft edge, with no search and no noise.
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 0, binding = 1) uniform sampler2D map;
layout(location = 0) flat in vec4 v_rows[4];
layout(location = 4) flat in vec4 v_cell;
layout(location = 5) flat in vec4 v_depth;
layout(location = 6) flat in vec4 v_look;
layout(location = 0) out vec4 o_color;

vec3 place_at(ivec2 pixel)                                      // metres from the object's middle: across the light, across it, along it
{
    vec4 p = vec4(vec2(pixel) + 0.5, texelFetch(depth, clamp(pixel, ivec2(0), textureSize(depth, 0) - 1), 0).r, 1.0);
    return vec3(dot(v_rows[0], p), dot(v_rows[1], p), dot(v_rows[2], p)) / dot(v_rows[3], p);
}
#include "shadow.glsl"

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec3 at = place_at(pixel);
    float w = v_depth.w + at.z, along = at.z - v_depth.x;       // from the light; past where the object begins
    vec2 uv = at.xy * v_cell.w / w + 0.5;
    if (any(greaterThan(abs(uv - 0.5), vec2(0.5))) || along <= 0.0 || at.z >= v_depth.z) discard;
    vec2 where = v_cell.xy + uv * v_cell.z;
    float last = abs(v_look.w);
    vec2 wide = textureLod(map, where, last).rg;
    if (wide.x <= 0.0) discard;                                 // nothing of it anywhere near this ray
    // What faces away from the light has none of it to lose.
    vec3 eye = vec3(v_rows[0].z, v_rows[1].z, v_rows[2].z) / v_rows[3].z, n = way_up(pixel, at, eye);
    float facing = n == vec3(0.0) ? 1.0 : smoothstep(0.02, 0.22, dot(n, normalize(vec3(-at.xy, -w))));
    if (facing <= 0.0) discard;
    float gap = along - wide.y / wide.x * v_depth.y;            // from the object to the place
    float level = min(log2(clamp(gap * v_look.y, 1.0, v_look.z)), last);
    float a = shade_behind(where, level, along, v_depth.y, v_look.w < 0.0) * facing * (1.0 - smoothstep(0.4 * v_depth.z, v_depth.z, at.z)) * v_look.x;
    if (a <= 0.0) discard;
    o_color = vec4(0.0, 0.0, 0.0, a);
}
