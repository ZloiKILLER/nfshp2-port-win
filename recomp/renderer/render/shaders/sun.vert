#version 460
#extension GL_GOOGLE_include_directive : require
// One layer of the sun's glare over its place on the picture, as strong as the part of the sun that nothing stands before
// (render/records.h, SunRecord).
#include "view.glsl"
layout(set = 1, binding = 5) uniform sampler2D depth;
layout(location = 0) in vec4 s_place;           // from the eye; w: the layer's depth, 0: what stands before the sun hides it, 1: it lies over everything
layout(location = 1) in vec4 s_offset;          // xy: from the sun, parts of the picture's height; z: angle, w: sweep
layout(location = 2) in vec4 s_color;
layout(location = 3) in uvec2 s_texture;        // the picture; 1: covers, else is added; 2: the sun's disc
layout(location = 4) in vec4 s_size;            // width and height, parts of the picture's height; the same of the spot that is looked at, half of it
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) flat out uvec2 v_texture;
void main()
{
    v_uv = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1 & 1);
    v_texture = s_texture;
    v_color = vec4(0.0);
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
    vec4 c = view.to_clip * vec4(s_place.xyz, 1.0);
    if (c.w <= 0.0) return;
    vec2 at = c.xy / c.w;
    if (any(greaterThan(abs(at), vec2(1.3)))) return;

    const int kGrid = 32;                       // looks to a side: as the game counts, so a thin pole takes as little of the sun as there
    float open = 0.0;
    vec2 middle = (at * 0.5 + 0.5) * view.picture.xy;
    for (int i = 0; i < kGrid * kGrid; ++i) {
        vec2 p = middle + ((vec2(i % kGrid, i / kGrid) + 0.5) / float(kGrid) * 2.0 - 1.0) * s_size.zw * view.picture.y;
        if (all(greaterThanEqual(p, vec2(0.0))) && all(lessThan(p, view.picture.xy)) && texelFetch(depth, ivec2(p), 0).r <= 0.0) open += 1.0;
    }
    open /= float(kGrid * kGrid);
    if (open <= 0.0) return;

    float angle = s_offset.z + s_offset.w * at.x * 0.5, s = sin(angle), k = cos(angle);
    vec2 side = v_uv * 2.0 - 1.0;
    vec2 turned = vec2(side.x * k + side.y * s, side.y * k - side.x * s) * (s_size.xy * 0.5) + s_offset.xy;        // parts of the picture's height
    gl_Position = vec4(at + turned * 2.0 * vec2(view.picture.y * view.picture.z, 1.0), s_place.w, 1.0);
    v_color = vec4(s_color.rgb, s_color.a * open);
}
