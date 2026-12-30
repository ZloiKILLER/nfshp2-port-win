#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// Laid over what is behind or added to it, by alpha; fogged at its own depth. The colour goes out times its alpha, so both are one blend.
#include "textures.glsl"
#include "view.glsl"
#include "own_level.glsl"
#include "radiance.glsl"
#include "fog.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in uint v_texture;
layout(location = 3) flat in vec3 v_kind;
layout(location = 4) flat in uint v_levels;
layout(location = 5) flat in uint v_source;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture_there(v_texture, v_uv, v_levels) * v_color;
    float a = min(t.a, v_kind.y > 0.0 ? 1.0 : 2.0);                 // alpha.glsl
    if (a < v_kind.x) discard;
    float fog = fog_cover(gl_FragCoord.w, view.fog_curve) * v_kind.z;
    vec3 c = shining(min(t.rgb, 1.0), v_source) * (1.0 - fog) + view.fog_color.rgb * (fog * v_kind.y);
    o_color = vec4(c * a, a * v_kind.y);
}
