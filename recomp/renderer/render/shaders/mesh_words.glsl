// MERGED (Direct3D 11): the triangles of many draws are one list the card made (gather.comp). An index says which vertex of its mesh and
// which draw of its row, and the vertex shader takes both out of plain memory. render/packed_vertex.h, render/gather.h.
layout(set = 2, binding = 0, std430) readonly buffer Vertices { uint vertex_words[]; };
const uint kVertexBits = 18u;
uint vertex_of_mesh() { return uint(gl_VertexIndex) & ((1u << kVertexBits) - 1u); }
uint draw_of_row() { return uint(gl_VertexIndex) >> kVertexBits; }

vec3 position_at(uint vertex) { return uintBitsToFloat(uvec3(vertex_words[vertex * 8u], vertex_words[vertex * 8u + 1u], vertex_words[vertex * 8u + 2u])); }
vec4 normal_at(uint vertex)
{
    uint n = vertex_words[vertex * 8u + 3u];
    return vec4(uvec4(n, n >> 10, n >> 20, n >> 30) & uvec4(1023u, 1023u, 1023u, 3u)) / vec4(1023.0, 1023.0, 1023.0, 3.0);
}
vec4 color_at(uint vertex) { return vec4(unpackHalf2x16(vertex_words[vertex * 8u + 4u]), unpackHalf2x16(vertex_words[vertex * 8u + 5u])); }
vec2 uv_at(uint vertex) { return uintBitsToFloat(uvec2(vertex_words[vertex * 8u + 6u], vertex_words[vertex * 8u + 7u])); }
