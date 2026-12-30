#version 460
#extension GL_GOOGLE_include_directive : require
// A square of smoke, spark, dust, rain or flare, between where it was a step before and where it is (render/records.h, ParticleRecord).
#include "view.glsl"
#include "fog.glsl"
layout(location = 0) in vec3 p_before;
layout(location = 1) in vec3 p_now;
layout(location = 2) in vec4 p_size;            // before, now: width and height
layout(location = 3) in vec2 p_angle;
layout(location = 4) in vec4 p_color_before;
layout(location = 5) in vec4 p_color_now;
layout(location = 6) in vec4 p_uv;
layout(location = 7) in vec3 p_along;
layout(location = 8) in vec4 p_kind;            // soft depth, depth bias, covers (0: is added, above 1: cut out by its alpha), fogged + 2 x its light source
layout(location = 9) in uint p_texture;
layout(location = 10) in vec4 p_uv_before;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) out vec4 v_fog;            // the fog's colour as much as it covers; w: what is left of the particle's own
layout(location = 3) out float v_ahead;
layout(location = 4) flat out uint v_texture;
layout(location = 5) flat out vec3 v_kind;      // one over the soft depth, covers; how far its drawing is from the cell before to this one
layout(location = 6) out vec2 v_uv_before;
layout(location = 7) flat out uint v_source;    // radiance.glsl
void main()
{
    float t = view.right.w;
    vec3 at = mix(p_before, p_now, t) - view.eye.xyz;
    vec2 size = mix(p_size.xy, p_size.zw, t) * 0.5;
    float angle = mix(p_angle.x, p_angle.y, t);
    vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1 & 1);
    vec2 side = corner * 2.0 - 1.0;
    vec3 across = view.right.xyz, along = view.down.xyz;
    if (dot(p_along, p_along) > 0.0) {
        along = normalize(p_along);
        vec3 c = cross(along, at);
        across = c / max(length(c), 1e-6);
    } else {
        float s = sin(angle), k = cos(angle);
        side = vec2(side.x * k - side.y * s, side.x * s + side.y * k);          // turned, then stretched: the picture turns within its shape
    }
    vec3 place = at + across * (side.x * size.x) + along * (side.y * size.y);
    gl_Position = view.to_clip * vec4(place, 1.0);
    float ahead = gl_Position.w;
    if (p_kind.y != 0.0 && ahead > 0.0) gl_Position.z = clamp(depth_of(1.0 / max(ahead - p_kind.y, 1e-3)), 0.0, 1.0) * ahead;
    gl_Position.z = layer_depth(gl_Position, view.layer.z);
    uint kind = uint(p_kind.w);
    v_source = kind >> 1;
    float fog = float(kind & 1u) * fog_cover(1.0 / max(dot(at, view.ahead.xyz), 1e-3), view.fog_curve);
    v_uv = mix(p_uv.xy, p_uv.zw, corner);
    v_uv_before = mix(p_uv_before.xy, p_uv_before.zw, corner);
    v_color = mix(p_color_before, p_color_now, t);
    v_fog = vec4(view.fog_color.rgb * (fog * min(p_kind.z, 1.0)), 1.0 - fog);
    v_ahead = ahead;
    v_texture = p_texture;
    v_kind = vec3(p_kind.x > 0.0 ? 1.0 / p_kind.x : 0.0, p_kind.z, p_uv == p_uv_before ? 1.0 : t);
}
