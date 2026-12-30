// A lit surface: three lights and the ambient one, all per vertex, as the game does it. With the reflection (paint, glass) also where it
// looks into the picture of the surroundings: around.glsl.
#include "view.glsl"
#include "draw_in.glsl"
#include "surface.glsl"
#include "ways.glsl"
#ifdef SIDE_MIRRORS
#include "side_mirrors_vert.glsl"
layout(location = 8) out vec4 v_side[2];
layout(location = 10) flat out vec4 v_cell[2];
layout(location = 12) flat out vec4 v_soft[2];
#endif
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

layout(location = 7) flat out uint v_levels;                 // own_level.glsl
layout(location = 14) flat out uint v_source;                // radiance.glsl
void main()
{
    v_levels = a_levels;
    v_source = light_source();
    vec3 at = place();
    gl_Position = clip_place(at);
    v_uv = a_uv + d_more.xy;
    v_texture = d_ids.x & 0xffffu;
    v_cut = d_more.z;

    Surface s = surface_of(d_ids.z);
    Rig rig = rigs[d_ids.y & 0xffffu];                       // over it: the side mirrors (render/records.h, kPairShift)
    vec3 n = normal_in_world();
    vec3 r = reflect(normalize(at), n);
#ifdef SIDE_MIRRORS
    for (int i = 0; i < 2; ++i) {
        SideMirror m = side_mirrors[(d_ids.y >> 16) * 2u + uint(i)];
        v_side[i] = beside(m, at + view.eye.xyz, n);
        v_cell[i] = vec4(m.cell.xyz, m.middle.w);
        v_soft[i] = vec4(m.look.xyz, m.cell.w);
    }
#endif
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
    // Into a showroom's round picture it looks by the game's quick roots: a little nearer to the picture's middle, where the lamps are, on
    // bonnets and roofs seen along them.
    bool in_round = view.cube_right.w == kRoundPicture;
    vec3 q = vec3(dot(r, view.around_right.xyz), dot(r, view.around_down.xyz), dot(r, view.around_ahead.xyz));
    if (in_round) q *= length(at) * quick_root(at);
    float along = clamp(0.5 + 0.5 * q.z, 0.0, 1.0);                                 // 0: it shows what is behind the camera
    bool by_map = gloss && s.specular.w > 0.0;                                      // else, on paint: a showroom's
    float strength = by_map && by_vertex ? vertex.a : by_map ? gloss_of(first, s) : mix(s.shine.z, s.shine.w, along);
    v_reflects = by_map ? vec4(0.0, strength, view.spread.z, 0.0) : gloss ? vec4(0.0, 0.0, 0.0, strength) : vec4(strength, 0.0, 0.0, 0.0);
    bool by_pixel = view.cube_right.w == kByPixel;
    vec3 h = vec3(q.xy, 1.0 - q.z);
    float root = in_round ? quick_root(h) : 1.0 / max(length(h), 1e-4);
    v_look = by_pixel ? in_cube(at) : vec3(h.xy * (0.5 * root) + 0.5, 0.0);
    v_normal = by_pixel ? in_cube(n) : vec3(0.0);
}
