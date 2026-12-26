// Triangles. Plain floats: how they are packed for the card is the renderer's own business.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/geometry.h"
#include "core/math.h"
#include "core/name.h"
#include "world/ids.h"

namespace world {

// Which level of detail of its picture a surface shows by the game's own reckoning (import/common/own_level.h), for
// render::TextureFilter::own.
struct LevelRule {
    static constexpr float kByCard = -1000;             // the card finds the level itself: what the game's data does not have
    static constexpr float kUnsaid = -999;              // the data does not say: a texel to a pixel as far away as the camera's focal length
    static constexpr float kSmallest = 1000;            // always the smallest level
    float repeats = kByCard;            // or the binary logarithm of how many times the picture repeats in a metre of the surface
    float steepness = 1;                // how many levels each doubling of the distance is: 1 or 2
    friend bool operator==(const LevelRule &, const LevelRule &) = default;
};

struct Vertex {
    core::Vec3 position;
    core::Vec3 normal;                  // length 1, or zero where the data has none
    core::Vec4 colour{1, 1, 1, 1};      // rgb 0..2: 1 leaves the texture as it is, 2 doubles it. a 0..1
    core::Vec2 uv;                      // 0..1 over the picture, v down from its top row; outside it repeats or clamps
    LevelRule levels{};
};

// Every triangle of the part faces a direction within `angle` of `axis`. Seen from a direction v (camera to part) the part cannot be
// seen if dot(v, axis) > sin(angle) for all of the part. `angle` of a quarter turn or more: always drawn.
struct FacingCone {
    core::Vec3 axis;
    float angle = core::kPi;            // radians
    bool can_cull() const { return angle < core::kPi * 0.5f; }
};

// A run of triangles with one material: what the renderer draws and leaves out.
struct Submesh {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::uint32_t first_vertex = 0;     // the vertices it uses lie in [first_vertex, first_vertex + vertex_count)
    std::uint32_t vertex_count = 0;
    MaterialId material;
    core::Aabb bounds;
    FacingCone cone;
};

struct BoneWeight {                     // of a vertex that hangs on two bones: position = lerp(b, a, weight)
    std::uint8_t bone_a = 0;
    std::uint8_t bone_b = 0;
    float weight_a = 1;
};

struct Mesh {
    std::string name;
    core::NameHash hash;

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;                 // three a triangle, counter-clockwise seen from its front, from vertex 0 of the mesh
    std::vector<Submesh> submeshes;                     // opaque ones first
    std::vector<BoneWeight> bones;                      // one a vertex, or empty
    core::Aabb bounds;
    core::Affine pivot;                                 // where the mesh turns about and is fixed to others by

    bool keeps_file_order = false;                      // vertices are those of the file, in its order: a car's damage keys count them so
};

} // namespace world
