// What the processor and the shaders pass to each other: the same structures as in render/shaders (named there).
#pragma once
#include <array>
#include <cstdint>

#include "core/math.h"
#include "world/instance.h"
#include "world/surface_ranks.h"

namespace render {

using core::Mat4;
using core::Vec2;
using core::Vec3;
using core::Vec4;

struct ViewData {                       // view.glsl
    Mat4 to_clip;
    Vec4 right, down, ahead;
    Vec4 eye;
    Vec4 fog_color;
    Vec4 fog_curve;
    Vec4 depth_line;
    Vec4 picture;
    Vec4 spread;
    Vec4 around_right, around_down, around_ahead;
    Vec4 cube_right, cube_down, cube_ahead;
    Vec4 layer;
    Vec4 smoke;                         // asked by no shader since smoke_depth.frag; its room stays, or every shader would be another one
    Vec4 looks;
    Vec4 past_white{1, 0, 0, 0};
};

struct CullView {                       // cull.glsl
    Mat4 to_clip;
    std::array<Vec4, 6> planes;
    Vec4 eye;
    Vec4 picture;
    Vec4 layer;
};

inline constexpr std::uint32_t kMoving = 0x80000000u;                   // in Candidate::object, submesh and surface: of the step's own list

enum DrawFlag : std::uint32_t {         // in Candidate::flags
    kGloss = 1,                         // the reflection goes by the gloss map in the texture's alpha
    kCovers = 2,                        // blended: over what is behind; else added to it
    kFacesCamera = 4,
    kAlwaysDrawn = 8,                   // never culled: the sky, the cockpit
    kRaised = 64,                       // scenery that stands higher in a car's surroundings: world::kRaisedInReflection
    kUnderFloor = 128,                  // world::InstanceFlag::under_floor
};
inline constexpr std::uint32_t kLayerShift = 4, kCutShift = 8, kSlideShift = 16, kRankShift = 28;
inline constexpr std::uint32_t kLightShift = 27;                        // in Candidate::surface, over its number: world::LightSource of its picture, four bits
inline constexpr std::uint32_t kMostSlides = 1u << (kRankShift - kSlideShift);
// How much of a layer (LayerStep) one rank of world::SurfaceRanks is. A surface's place is off by a quarter of a millimetre, that is a float's
// step two kilometres from the middle of the world: this is more from two metres on, and all ranks together stay under the next layer.
inline constexpr float kRankStep = 1.0f / (world::kHighestRank + 1);

struct Candidate {                      // a submesh of an object that a view may show
    std::uint32_t object = 0;
    std::uint32_t submesh = 0;
    std::uint32_t textures = 0;         // the second one in the high half
    std::uint32_t light = 0;
    std::uint32_t surface = 0;
    std::uint32_t seen = 0xffffffffu;   // where its mark from picture to picture is; none for what moves
    std::uint32_t bucket = 0;
    std::uint32_t flags = 0;
};

struct SubmeshRecord {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::int32_t first_vertex = 0;
    std::uint32_t spare = 0;
    Vec4 center;
    Vec4 half_size;                     // w: the sine of the facing cone's angle; 1: it hides nothing
    Vec4 cone;                          // its axis
};

struct ObjectRecord {                   // a placement by rows, and the tint
    Vec4 row0{1, 0, 0, 0}, row1{0, 1, 0, 0}, row2{0, 0, 1, 0};
    Vec4 tint{1, 1, 1, 1};
};

struct SurfaceRecord {                  // surface.glsl
    Vec4 diffuse{1, 1, 1, 1};
    Vec4 specular;
    Vec4 shine{1, 0, 0, 1};
};

struct RigRecord {
    std::array<Vec4, 3> direction;
    std::array<Vec4, 3> color;
    Vec4 ambient{1, 1, 1, 0};
};

struct SideMirrorRecord {               // side_mirrors_vert.glsl
    Vec4 across, down, along, middle, cell, look;
};
using SideMirrorPair = std::array<SideMirrorRecord, 2>;                 // of one car
inline constexpr std::uint32_t kPairShift = 16;                         // in Candidate::light, over the rig: which pair shades it; 0: none

struct BucketRecord {
    std::uint32_t first = 0, count = 0;
    std::uint32_t chunk = 0, spare = 0;                 // of its indices
};

struct DrawCommand {                    // as every card reads them
    std::uint32_t index_count = 0, instance_count = 1, first_index = 0;
    std::int32_t first_vertex = 0;
    std::uint32_t first_instance = 0;
};

struct DrawRecord {                     // draw_in.glsl, once a draw
    Vec4 row0, row1, row2;              // from the eye
    Vec4 tint;
    Vec4 more;
    std::uint32_t textures = 0, light = 0, surface = 0, flags = 0;          // merged: above the flags the mesh's first vertex (cull_emit_merged.glsl)
};
inline constexpr std::uint32_t kFirstVertexShift = 8;

struct BoneRecord {
    Vec4 row0, row1, row2;
};

struct ParticleRecord {                 // particle.vert, once a square
    Vec3 before, now;
    Vec4 size;
    Vec2 angle;
    Vec4 color_before, color_now;
    Vec4 uv;
    Vec3 along;
    Vec4 kind;                          // soft depth, depth bias, covers (0: is added, above 1: and is cut out by its alpha), fogged + 2 x world::LightSource
    std::uint32_t texture = 0;
    Vec4 uv_before;
};

struct RibbonVertex {                   // ribbon.vert
    Vec3 before, now;
    Vec4 color;
    Vec2 uv;
};
struct RibbonRecord {
    Vec4 kind;                          // depth bias, covers, fogged, layer
    std::uint32_t texture = 0;
};

struct SunRecord {                      // sun.vert
    Vec4 place, offset, color;          // place.w: its depth
    Vec4 size;                          // zw: half of the spot that is looked at for what stands before the sun
    std::uint32_t texture = 0, kind = 0;                // kind: 1: covers, 2: the sun's disc
};

struct ShadowRecord {                   // shadow_box.vert
    Vec4 row0, row1, row2, row3;        // from the picture (pixel, depth) to the place about the object's middle, along the cell's axes, times the fourth
    Vec4 cell, depth, look;
};

struct LampBlock {                      // shadow_lamps.frag: one object's lamps
    struct Lamp {
        Vec4 place;                     // from the object's middle; how much of its light there is
        Vec4 ends;                      // ShadowLamp::ends, about the object's middle
        Vec4 across;                    // the cell's first axis; the tangent of its half angle
        Vec4 cell;                      // corner and size in the map; its texels across
        Vec4 along;                     // where the object begins on the lamp's axis, its depth there
    };
    Vec4 row0, row1, row2, row3;        // from the picture (pixel, depth) to the place about the middle, times the fourth
    Vec4 head;                          // lamps, strength, the soft edge times, the map's last level
    Vec4 eye;                           // from the middle
    Lamp lamps[4];
};

struct GroundShadeRecord {              // ground_shade.vert
    Vec4 row0, row1, row2, row3;
    Vec4 look;
    std::uint32_t texture = 0;
};

inline constexpr std::uint32_t kNoMask = 0xffffffff;    // quad.frag
struct QuadVertex {                     // quad.vert
    Vec2 position;
    Vec3 uv;                            // times the third
    Vec4 color;
    std::uint32_t texture = 0, covers = 0;              // covers: 1, and 2 for PlannedQuad::past_whole; above its lowest eight bits where the alpha is cut, of 255
    Vec4 cell{-1e9f, -1e9f, 1e9f, 1e9f};
    Vec2 mask_uv;
    std::uint32_t mask = kNoMask;
};

inline ObjectRecord object_record(const core::Affine &a, Vec4 tint, Vec3 eye = {})
{
    return {{a.x.x, a.y.x, a.z.x, a.origin.x - eye.x}, {a.x.y, a.y.y, a.z.y, a.origin.y - eye.y}, {a.x.z, a.y.z, a.z.z, a.origin.z - eye.z}, tint};
}

SurfaceRecord surface_record(const world::SurfaceLight &light, bool gloss_in_alpha);
RigRecord rig_record(const world::LightRig &rig);
RigRecord default_rig();                // a surface in it shows its texture as it is

} // namespace render
