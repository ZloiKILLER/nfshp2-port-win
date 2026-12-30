#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// Glass: lit, laid over what is behind it by its alpha, the reflection on top; fogged at its own depth.
#include "textures.glsl"
#include "view.glsl"
#include "own_level.glsl"
#include "radiance.glsl"
#include "around.glsl"
#include "fog.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 3) in vec4 v_reflects;
layout(location = 4) flat in uint v_texture;
layout(location = 5) flat in float v_cut;
layout(location = 7) flat in uint v_levels;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture_there(v_texture, v_uv, v_levels);
    float a = clamp(t.a * v_color.a, 0.0, 1.0);
    if (a < v_cut) discard;
    float fog = fog_cover(gl_FragCoord.w, view.fog_curve);
    vec3 own = mix(clamp(t.rgb * v_color.rgb, 0.0, 1.0), view.fog_color.rgb, fog) * a;
    vec3 there = around(), seen = there * v_reflects.x + min(there * v_color.rgb, 1.0) * (t.a * v_reflects.y + v_reflects.w);
    if (shows_past_white()) seen += glint(clamp(seen, 0.0, 1.0), 0.16);
    o_color = vec4(own + seen * (1.0 - fog), a);
}
