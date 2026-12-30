// A vertex of a mesh, and what is the same for the whole draw: the record the culling wrote (cull_emit.comp, render/records.h).
#include "color_words.glsl"
#ifdef MERGED
#include "mesh_words.glsl"
layout(set = 2, binding = 1, std430) readonly buffer Draws { uvec4 draw_words[]; };     // DrawRecord; above its flags the mesh's first vertex
layout(push_constant) uniform Push { uint first_draw; } row;
uint draw_ = (row.first_draw + draw_of_row()) * 6u;
uvec4 ids_ = draw_words[draw_ + 5u];
uint vertex_ = (ids_.w >> 8) + vertex_of_mesh();
vec3 a_position = position_at(vertex_);
vec4 a_normal = normal_at(vertex_);
uvec2 a_color_words = color_words_at(vertex_);
vec2 a_uv = uv_at(vertex_);
vec4 d_row0 = uintBitsToFloat(draw_words[draw_]), d_row1 = uintBitsToFloat(draw_words[draw_ + 1u]), d_row2 = uintBitsToFloat(draw_words[draw_ + 2u]);
vec4 d_tint = uintBitsToFloat(draw_words[draw_ + 3u]), d_more = uintBitsToFloat(draw_words[draw_ + 4u]);
uvec4 d_ids = ids_;
#else
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec4 a_normal;      // 0..1 stands for -1..1; w 0: there is none
layout(location = 2) in uvec4 a_color_shorts;
layout(location = 3) in vec2 a_uv;
layout(location = 4) in vec4 d_row0;        // the placement, from the eye
layout(location = 5) in vec4 d_row1;
layout(location = 6) in vec4 d_row2;
layout(location = 7) in vec4 d_tint;
layout(location = 8) in vec4 d_more;        // xy: how far the picture has slid; z: alpha_cut; w: the layer
layout(location = 9) in uvec4 d_ids;        // texture | second texture << 16, light, surface, flags
uvec2 a_color_words = words_of(a_color_shorts);
#endif
vec4 a_color = color_of(a_color_words);
uint a_levels = levels_of(a_color_words);    // own_level.glsl

const uint kLightShift = 27u;               // render/records.h
uint light_source() { return bitfieldExtract(d_ids.z, int(kLightShift), 4); }           // radiance.glsl

const uint kGloss = 1u;                     // render/records.h, DrawFlag
const uint kCovers = 2u;
const uint kUnderFloor = 128u;

vec3 place()
{
    vec4 p = vec4(a_position, 1.0);
    vec3 at = vec3(dot(d_row0, p), dot(d_row1, p), dot(d_row2, p));
    if ((d_ids.w & kUnderFloor) != 0u) at.z = min(at.z, -view.eye.z);           // what would stand out of the floor lies flat under it
    return at;
}
vec4 clip_place(vec3 at) { vec4 c = view.to_clip * vec4(at, 1.0); c.z = layer_depth(c, d_more.w); return c; }
