#version 460
#extension GL_GOOGLE_include_directive : require
// A lit surface: three lights and the ambient one, all per vertex, as the game does it. With the reflection (paint, glass) also where it
// looks into the picture of the surroundings: around.glsl.
#include "view.glsl"
#include "draw_in.glsl"
#include "surface.glsl"
#include "ways.glsl"
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) out vec3 v_look;
layout(location = 3) out vec4 v_reflects;       // the reflection's strength. x: alone, y: times colour and the texture's alpha, a gloss map;
                                                // z: how much of the paint it hides (chrome); w: times colour
layout(location = 4) flat out uint v_texture;
layout(location = 5) flat out float v_cut;
layout(location = 6) out vec3 v_normal;

vec3 in_cube(vec3 v)
{
    return view.cube_right.xyz * dot(v, view.around_right.xyz) + view.cube_down.xyz * dot(v, view.around_down.xyz) + view.cube_ahead.xyz * dot(v, view.around_ahead.xyz);
}

void main()
{
    vec3 at = place();
    gl_Position = clip_place(at);
    v_uv = a_uv + d_more.xy;
    v_texture = d_ids.x & 0xffffu;
    v_cut = d_more.z;

    Surface s = surface_of(d_ids.z);
    Rig rig = rigs[d_ids.y];
    vec3 n = normal_in_world();
    vec3 r = reflect(normalize(at), n);
    vec3 light = rig.ambient.rgb;
    float first = 0.0;
    for (int i = 0; i < 3; ++i) {
        float shines = shine(dot(r, rig.direction[i].xyz), s);
        if (i == 0) first = shines;
        light += rig.color[i].rgb * (s.diffuse.rgb * max(dot(n, rig.direction[i].xyz), 0.0) + s.specular.rgb * shines);
    }
    vec4 vertex = a_color * d_tint;
    bool by_vertex = s.diffuse.w < 0.0;
    v_color = vec4(clamp(by_vertex ? vertex.rgb : light * mix(vec3(1.0), vertex.rgb, s.diffuse.w), 0.0, 2.0), vertex.a);

    bool gloss = (d_ids.w & kGloss) != 0u;
    float along = clamp(0.5 + 0.5 * dot(r, view.around_ahead.xyz), 0.0, 1.0);       // 0: it shows what is behind the camera
    bool by_map = gloss && s.specular.w > 0.0;                                      // else, on paint: a showroom's
    float strength = by_map && by_vertex ? vertex.a : by_map ? gloss_of(first, s) : mix(s.shine.z, s.shine.w, along);
    v_reflects = by_map ? vec4(0.0, strength, view.spread.z, 0.0) : gloss ? vec4(0.0, 0.0, 0.0, strength) : vec4(strength, 0.0, 0.0, 0.0);
    bool by_pixel = view.cube_right.w == kByPixel;
    vec3 q = vec3(dot(r, view.around_right.xyz), dot(r, view.around_down.xyz), 1.0 - dot(r, view.around_ahead.xyz));
    v_look = by_pixel ? in_cube(at) : vec3(q.xy * (0.5 / max(length(q), 1e-4)) + 0.5, 0.0);
    v_normal = by_pixel ? in_cube(n) : vec3(0.0);
}
