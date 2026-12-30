#version 460
#extension GL_GOOGLE_include_directive : require
// Triangles the game makes in the world itself: skid marks, lightning (render/records.h, RibbonVertex and RibbonRecord).
#include "view.glsl"
layout(location = 0) in vec3 a_before;
layout(location = 1) in vec3 a_now;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec2 a_uv;
layout(location = 4) in vec4 d_kind;            // depth bias, covers (0: is added), fogged, layer
layout(location = 5) in uint d_texture;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) flat out uint v_texture;
layout(location = 3) flat out vec3 v_kind;
layout(location = 4) flat out uint v_levels;                 // own_level.glsl
layout(location = 5) flat out uint v_source;                 // radiance.glsl
void main()
{
    v_levels = 1u;
    v_source = 0u;
    gl_Position = view.to_clip * vec4(mix(a_before, a_now, view.right.w) - view.eye.xyz, 1.0);
    float ahead = gl_Position.w;
    // Only past the near plane (z < w): a corner nearer than that keeps its own depth, or what is seen of its piece sinks under the road.
    if (d_kind.x != 0.0 && gl_Position.z < ahead) gl_Position.z = clamp(depth_of(1.0 / max(ahead - d_kind.x, 1e-3)), 0.0, 1.0) * ahead;
    gl_Position.z = layer_depth(gl_Position, max(d_kind.w, view.layer.z));
    v_uv = a_uv;
    v_color = a_color;
    v_texture = d_texture;
    v_kind = vec3(0.0, d_kind.y, d_kind.z);
}
