#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// (texture + the shine's picture x gloss) x vertex colour; the texture's alpha is the gloss map. ADDED: a wet road's shine, which is a
// surface of its own over it: both of them x gloss, on top of what is there.
layout(constant_id = 0) const bool CUT = false;
layout(constant_id = 1) const bool ADDED = false;
#include "textures.glsl"
#include "view.glsl"
#include "own_level.glsl"
#include "radiance.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) in float v_gloss;
layout(location = 3) flat in uvec2 v_textures;
layout(location = 4) flat in float v_cut;
layout(location = 5) flat in uint v_levels;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture_there(v_textures.x, v_uv, v_levels);
    if (CUT && t.a * v_color.a < v_cut) discard;
    vec3 shape = picture(v_textures.y, v_uv).rgb;
    float gloss = t.a * v_gloss;
    vec3 c = ADDED ? (t.rgb + shape) * gloss : t.rgb + shape * gloss;
    vec3 shown = clamp(c * v_color.rgb, 0.0, 1.0);
    if (shows_past_white()) {
        shown += max(max(c * v_color.rgb - 1.0, 0.0), glint(clamp((ADDED ? c : shape * gloss) * v_color.rgb, 0.0, 1.0), 0.20));
        if (!ADDED) shown += 0.08 * view.past_white.y * clamp(v_color.rgb - 1.0, 0.0, 1.0) * t.rgb;
    }
    o_color = vec4(shown, ADDED ? 0.0 : 1.0);
}
