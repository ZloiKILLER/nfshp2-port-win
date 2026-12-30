#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// The sky: texture x vertex colour, under all of the fog there is. Its see-through part (the clouds at the top) lies over the rest.
layout(constant_id = 0) const bool kOver = false;
#include "view.glsl"
#include "radiance.glsl"
#include "textures.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in uint v_texture;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture(v_texture, v_uv) * v_color;
    float a = kOver ? clamp(t.a, 0.0, 1.0) : 1.0;
    o_color = vec4(mix(shining_sky(clamp(t.rgb, 0.0, 1.0)), view.fog_color.rgb, view.fog_curve.w) * a, a);
}
