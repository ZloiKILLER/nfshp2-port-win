#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// Texture x vertex colour. CUT: pixels whose alpha is too low are left out.
// Where a pixel is larger than a texel the smoothed alpha is the mean of bars and gaps, and under the cut a whole fence far off is gone. So
// joined pictures (render/joined.h) look at one point of the largest level, another one in each pixel and picture: a bar is hit as often as
// it is wide, at any distance. One picture alone would be grainy with it.
layout(constant_id = 0) const bool CUT = false;
#include "textures.glsl"
#include "view.glsl"
#include "own_level.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in uint v_texture;
layout(location = 3) flat in float v_cut;
layout(location = 4) flat in uint v_levels;
layout(location = 0) out vec4 o_color;

// 0..1 for a pixel, evenly spread among any nine neighbours: Jimenez's interleaved gradient noise. As many as are joined at a pixel see to it
// that one of them has the bar.
float noise(vec2 at, vec2 by) { return fract(52.9829189 * fract(dot(at + 5.588238 * view.looks.z, by))); }

float alpha_here(float smoothed)
{
    if (view.looks.z <= 0.0) return smoothed;
    vec2 across = dFdx(v_uv), down = dFdy(v_uv), size = picture_size(v_texture), a = across * size, d = down * size;
    if (max(dot(a, a), dot(d, d)) <= 1.0) return smoothed;
    vec2 at = vec2(noise(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)), noise(gl_FragCoord.xy + vec2(47.0, 17.0), vec2(0.00583715, 0.06711056))) - 0.5 + view.looks.xy;
    return picture_whole(v_texture, v_uv + across * at.x + down * at.y).a * v_color.a;
}

void main()
{
    vec4 t = picture_there(v_texture, v_uv, v_levels) * v_color;
    if (CUT && alpha_here(t.a) < v_cut) discard;
    o_color = vec4(clamp(t.rgb, 0.0, 1.0), 1.0);
}
