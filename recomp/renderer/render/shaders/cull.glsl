// What the three culling shaders share (render/records.h has the same structures).
struct Candidate { uint object, submesh, textures, light, surface, seen, bucket, flags; };
struct Submesh { uint first_index, index_count; int first_vertex; uint spare; vec4 center; vec4 half_size; vec4 cone; };
struct Object { vec4 row0, row1, row2, tint; };
struct Bucket { uint first, count, chunk, spare; };
struct DrawCommand { uint index_count, instance_count, first_index; int first_vertex; uint first_instance; };
struct DrawRecord { vec4 row0, row1, row2, tint, more; uvec4 ids; };

layout(set = 0, binding = 0, std140) uniform CullView {
    mat4 to_clip;           // from the eye
    vec4 planes[6];         // from the eye; inside is above 0
    vec4 eye;
    vec4 picture;           // width and height, pixels; z: how many levels the depth pyramid has
    vec4 layer;             // render/frame.h, LayerStep: part, flat
} view;
layout(set = 0, binding = 1, std430) readonly buffer Candidates { Candidate candidates[]; };
layout(set = 0, binding = 2, std430) readonly buffer Submeshes { Submesh submeshes[]; };
layout(set = 0, binding = 3, std430) readonly buffer StaticObjects { Object static_objects[]; };
layout(set = 0, binding = 4, std430) readonly buffer MovingObjects { Object moving_objects[]; };
layout(set = 0, binding = 6, std430) buffer Marks { uint marks[]; };    // a bit a candidate; from `before_at` on: how many before each word
layout(set = 0, binding = 14, std430) readonly buffer StepSubmeshes { Submesh step_submeshes[]; };       // of people, whose vertices are made anew
layout(push_constant) uniform Range { uint first, count, mode, before_at; } range;

const uint kNone = 0xffffffffu;
const uint kMoving = 0x80000000u;           // in Candidate::object and submesh
const uint kFacesCamera = 4u;               // in Candidate::flags; DrawFlag of render/records.h
const uint kAlwaysDrawn = 8u;
const uint kRaised = 64u;
const float kRaisedBy = 2.0;                // world::kRaisedInReflection
const uint kLayerShift = 4u, kCutShift = 8u, kSlideShift = 16u, kRankShift = 28u;
const float kRankStep = 1.0 / 16.0;

// MERGED: after those numbers, how many triangles the marks of each word stand for, and how many come before each word.
uint triangles_in(uint word) { return range.before_at * 2u + 1u + word; }
uint triangles_at(uint word) { return range.before_at * 3u + 1u + word; }

// How many layers nearer than its place it is drawn: its own, and a part of one by its rank among the surfaces of its plane.
float layer_of(Candidate c) { return float(c.flags >> kLayerShift & 3u) + float(c.flags >> kRankShift) * kRankStep; }
uint slide_of(Candidate c) { return bitfieldExtract(c.flags, int(kSlideShift), int(kRankShift - kSlideShift)); }

Submesh submesh_of(Candidate c) { return (c.submesh & kMoving) != 0u ? step_submeshes[c.submesh & ~kMoving] : submeshes[c.submesh]; }

Object object_of(Candidate c)
{
    Object o = (c.object & kMoving) != 0u ? moving_objects[c.object & ~kMoving] : static_objects[c.object];
    if ((c.object & kMoving) != 0u) return o;           // given from the eye
    o.row0.w -= view.eye.x;
    o.row1.w -= view.eye.y;
    o.row2.w -= view.eye.z;
    if ((c.flags & kRaised) != 0u) o.row2.w += kRaisedBy;
    if ((c.flags & kFacesCamera) != 0u) {               // turned about the world's z: x away from the camera
        vec2 away = vec2(o.row0.w, o.row1.w);
        away /= max(length(away), 1e-6);
        o.row0.xyz = vec3(away.x, -away.y, 0.0);
        o.row1.xyz = vec3(away.y, away.x, 0.0);
        o.row2.xyz = vec3(0.0, 0.0, 1.0);
    }
    return o;
}
