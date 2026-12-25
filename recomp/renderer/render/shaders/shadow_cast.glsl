// What a draw into a cell of the shadow map says: with every draw, or, MERGED, a record each (render/shadows.cpp, CastRecord).
#ifdef MERGED
#include "mesh_words.glsl"
struct Cast { mat4 to_cell; float opacity, cut; uint picture, first_vertex; };
layout(set = 2, binding = 1, std430) readonly buffer Casts { Cast casts[]; };
layout(push_constant) uniform Push { uint first_draw; } row;
uint cast_ = row.first_draw + draw_of_row();
uint vertex_ = casts[cast_].first_vertex + vertex_of_mesh();
mat4 to_cell = casts[cast_].to_cell;        // x, y: the cell's -1..1 times w; z: how far along the ray, 0..1 over the object
vec3 a_position = position_at(vertex_);
#else
layout(push_constant) uniform Push { mat4 to_cell; } u;
mat4 to_cell = u.to_cell;
layout(location = 0) in vec3 a_position;
#endif
