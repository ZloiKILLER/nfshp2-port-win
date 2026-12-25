#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// Texture x vertex colour. CUT: pixels whose alpha is too low are left out.
layout(constant_id = 0) const bool CUT = false;
#include "textures.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in uint v_texture;
layout(location = 3) flat in float v_cut;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture(v_texture, v_uv) * v_color;
    if (CUT && t.a < v_cut) discard;
    o_color = vec4(clamp(t.rgb, 0.0, 1.0), 1.0);
}
