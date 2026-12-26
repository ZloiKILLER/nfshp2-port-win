#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// A particle that hides what is behind it: a flying leaf, a splinter of glass. It writes the depth, so it does not read it as particle.frag
// does, and it is only where its picture is.
#include "textures.glsl"
#include "view.glsl"
#include "own_level.glsl"
#include "alpha.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) in vec4 v_fog;
layout(location = 4) flat in uint v_texture;
layout(location = 5) flat in vec3 v_kind;
layout(location = 6) in vec2 v_uv_before;
layout(location = 0) out vec4 o_color;
void main()
{
    vec2 dx = dFdx(v_uv_before), dy = dFdy(v_uv_before);
    bool own = view.spread.w != 0.0;
    vec4 t = own ? picture_of_many_at(v_texture, v_uv, far_level()) : picture_of_many(v_texture, v_uv);
    if (v_kind.z < 1.0) t = mix(own ? picture_of_many_at(v_texture, v_uv_before, far_level()) : picture_by(v_texture, v_uv_before, dx, dy), t, v_kind.z);
    t *= v_color;
    float a = with_edge(t.a, 1.0, v_kind.y - 1.0, fwidth(t.a));
    if (a < 0.5) discard;
    o_color = vec4((min(t.rgb, 1.0) * v_fog.w + v_fog.rgb) * a, a);
}
