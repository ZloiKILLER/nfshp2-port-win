#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// SOFT: it fades where it meets a surface instead of being cut by it. SMALL: into a smaller picture (small_smoke.h).
layout(constant_id = 0) const bool SOFT = false;
layout(constant_id = 1) const bool SMALL = false;
#include "textures.glsl"
#include "view.glsl"
#include "own_level.glsl"
#include "alpha.glsl"
layout(set = 1, binding = 5) uniform sampler2D depth;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) in vec4 v_fog;
layout(location = 3) in float v_ahead;
layout(location = 4) flat in uint v_texture;
layout(location = 5) flat in vec3 v_kind;
layout(location = 6) in vec2 v_uv_before;
layout(location = 0) out vec4 o_color;
void main()
{
    vec2 dx = dFdx(v_uv_before), dy = dFdy(v_uv_before);
    bool own = view.spread.w != 0.0;
    vec4 t = own ? picture_of_many_at(v_texture, v_uv, far_level()) : picture_of_many(v_texture, v_uv);        // one draw holds squares of several
    if (v_kind.z < 1.0) t = mix(own ? picture_of_many_at(v_texture, v_uv_before, far_level()) : picture_by(v_texture, v_uv_before, dx, dy), t, v_kind.z);
    t *= v_color;
    float covers = min(v_kind.y, 1.0), a = with_edge(t.a, covers, v_kind.y - covers, fwidth(t.a));
    if (SOFT) {
        ivec2 pixel = SMALL ? min(ivec2(gl_FragCoord.xy * view.smoke.xy), ivec2(view.picture.xy) - 1) : ivec2(gl_FragCoord.xy);
        float behind = 1.0 / (texelFetch(depth, pixel, 0).r * view.depth_line.x + view.depth_line.y);
        a *= clamp(max(behind - v_ahead, 0.0) * v_kind.x + (v_kind.x == 0.0 ? 1.0 : 0.0), 0.0, 1.0);
    }
    o_color = vec4((min(t.rgb, 1.0) * v_fog.w + v_fog.rgb) * a, a * covers);
}
