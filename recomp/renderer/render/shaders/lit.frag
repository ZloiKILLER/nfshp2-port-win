#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// Texture x the light on it. REFLECTS: plus the picture of the surroundings, by the gloss map in the texture's alpha if it has one.
layout(constant_id = 0) const bool CUT = false;
layout(constant_id = 1) const bool REFLECTS = false;
#include "textures.glsl"
#include "view.glsl"
#include "around.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 3) in vec4 v_reflects;
layout(location = 4) flat in uint v_texture;
layout(location = 5) flat in float v_cut;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture(v_texture, v_uv);
    if (CUT && t.a * v_color.a < v_cut) discard;
    vec3 c = t.rgb * v_color.rgb;
    if (REFLECTS) {
        vec3 there = around(), lit_there = min(there * v_color.rgb, 1.0);
        c = mix(clamp(c + there * v_reflects.x + lit_there * (t.a * v_reflects.y + v_reflects.w), 0.0, 1.0), lit_there, v_reflects.z);
    }
    o_color = vec4(clamp(c, 0.0, 1.0), 1.0);
}
