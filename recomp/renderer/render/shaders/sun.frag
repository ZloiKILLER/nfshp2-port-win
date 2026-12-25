#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
// The sun's glare, added to the picture or laid over it. The fog lies over both: over the glare as much as over what is seen there, over the
// sky all of it.
#include "textures.glsl"
#include "view.glsl"
#include "fog.glsl"
layout(set = 1, binding = 5) uniform sampler2D depth;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in uvec2 v_texture;
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture_of_many(v_texture.x, v_uv) * v_color;
    float covers = float(v_texture.y), a = min(t.a, covers > 0.0 ? 1.0 : 2.0);
    float d = texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r;
    float fog = d > 0.0 ? fog_cover(d * view.depth_line.x + view.depth_line.y, view.fog_curve) : view.fog_curve.w;
    o_color = vec4((min(t.rgb, 1.0) * (1.0 - fog) + view.fog_color.rgb * (fog * covers)) * a, a * covers);
}
