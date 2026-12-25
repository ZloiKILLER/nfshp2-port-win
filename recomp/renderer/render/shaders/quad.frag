#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// The two that lay what has an alpha past 1 (step.h, PlannedQuad::Lay).
layout(constant_id = 0) const bool TURN = false;
layout(constant_id = 1) const bool LEAST = false;
#include "textures.glsl"
#include "alpha.glsl"
layout(location = 0) in vec3 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in uvec2 v_texture;
layout(location = 3) flat in vec4 v_cell;
layout(location = 4) in vec2 v_mask_uv;
layout(location = 5) flat in uint v_mask;
layout(location = 0) out vec4 o_color;
const uint kNoMask = 0xffffffffu;              // render/records.h
void main()
{
    vec2 uv = v_uv.xy / v_uv.z;
    vec4 t = picture_by(v_texture.x, clamp(uv, v_cell.xy, v_cell.zw), dFdx(uv), dFdy(uv)) * v_color;
    float covers = float(v_texture.y & 1u), a = with_edge(t.a, covers, float(v_texture.y >> 8) / 255.0, fwidth(t.a));
    vec2 mask_dx = dFdx(v_mask_uv), mask_dy = dFdy(v_mask_uv);
    if (v_mask != kNoMask) a *= picture_by(v_mask, v_mask_uv, mask_dx, mask_dy).a;
    float past = t.a - 1.0;
    if (TURN || LEAST) {
        if (past <= 0.0) discard;
        vec3 own = min(t.rgb, 1.0) * t.a;
        o_color = TURN ? vec4(min(own, 1.0), past) : vec4(max(own - past, 0.0), 1.0);
        return;
    }
    if ((v_texture.y & 2u) != 0u && past > 0.0) discard;
    o_color = vec4(min(t.rgb, 1.0) * a, a * covers);
}
