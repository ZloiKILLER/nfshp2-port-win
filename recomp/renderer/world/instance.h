// A model standing in the world. The scenery's instances come from the import and stay; moving ones are given anew for each world step.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/flags.h"
#include "core/geometry.h"
#include "core/math.h"
#include "world/ids.h"
#include "world/material.h"

namespace world {

inline constexpr std::uint32_t kNone = 0xffffffffu;

enum class InstanceFlag : std::uint32_t {
    car = 1 << 0,                       // a car or a part of one
    casts_shadow = 1 << 1,
    no_ao = 1 << 2,                     // no shade round it: ambient occlusion reads the world's depth without it (all of a car)
    cockpit = 1 << 3,                   // the dashboard round the camera: drawn over the world, with its own depth range
    not_in_mirror = 1 << 4,
    not_in_reflection = 1 << 5,
    jumped = 1 << 7,                    // put somewhere else in this step: `previous` is no place it came from
    raised_in_reflection = 1 << 8,      // stands kRaisedInReflection higher in the pictures of a car's surroundings
    under_floor = 1 << 9,               // a mirror image in a floor that lies at z 0: nothing of it stands out of there
};
FLAG_ENUM(InstanceFlag)
using InstanceFlags = core::Flags<InstanceFlag>;
inline constexpr float kRaisedInReflection = 2;         // metres

using DynamicMeshId = core::Handle<struct DynamicMeshTag>;             // Renderer::add_dynamic_mesh

struct Instance {
    std::uint64_t id = 0;               // the same thing has the same number for as long as it lives
    std::uint64_t owner = 0;            // the thing it is a part of (a car for its wheels); itself if none

    LibraryId library;                  // empty in what an importer gives: the library it came in
    ModelId model;
    DynamicMeshId dynamic_mesh;         // valid: drawn instead of the model's nearest LOD (a dented body)

    core::Affine previous;              // at the world step before
    core::Affine current;               // at this one
    float previous_spin = 0;            // a wheel's own turn about its y, before the placement, in radians and not cut at a full turn:
    float current_spin = 0;             // a placement alone cannot say which way a fast wheel turned

    core::Vec4 tint{1, 1, 1, 1};        // times the vertex colour
    InstanceFlags flags;

    std::uint32_t light = kNone;        // Frame::light_rigs; none: lit materials take the view's own light
    std::uint32_t look = kNone;         // Frame::looks
    std::uint32_t first_bone = kNone;   // Frame::bones
    std::int32_t flip_book_page = -1;   // -1: by the scene's clock
    float motion_seconds = -1;          // where a RigidMotion stands; below 0: by the scene's clock
    float ahead_seconds = 0;            // how far its flip book and its motion are ahead of the scene's clock: flags in a row do not wave as one
};

// The textures of an instance's slots and the paint over them: a car's skin, its lamps on or off, a person's clothes.
struct InstanceLook {
    std::array<TextureRef, kTextureSlotCount> textures;                // by TextureSlot; an empty one: the material's own texture
    bool has_paint = false;
    SurfaceLight paint;                 // instead of the material's, on paint and lit surfaces whose slot is a skin's
};

struct BonePose {                       // from the model's space at rest to the space the instance is placed in, by Mesh::bones
    core::Affine previous;
    core::Affine current;
};

// The light on one object, worked out by the game's rule from the lights near it.
struct LightRig {
    struct Light {
        core::Vec3 direction;           // towards the light, length 1, in the world
        core::Vec3 colour;              // 1: a white wall facing it shows its texture as it is; up to 2
    };
    std::array<Light, 3> lights;
    core::Vec3 ambient;
    float sunlight = 1;                 // how much of the sun reaches the place, 0 in a tunnel: for the shadows. The colours have it in them already
};

} // namespace world
