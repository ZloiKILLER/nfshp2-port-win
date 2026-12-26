// A thing that can be placed: its meshes by distance, and what moves in it by itself.
#pragma once
#include <string>
#include <vector>

#include "core/geometry.h"
#include "core/math.h"
#include "core/name.h"
#include "world/ids.h"

namespace world {

// The smallest an object may look and still be drawn at all: see ModelLod::smallest_size.
inline constexpr float kSmallestDrawn = 1.0f / 96;

struct ModelLod {
    MeshId mesh;
    // Drawn while the object looks at least this big. The size is world::seen_size (world/camera.h): the model's radius over the
    // distance, as a part of half the whole picture's height, so it does not depend on the resolution or on a wide picture.
    float smallest_size = 0;
    bool faces_camera = false;          // turned about the world's z to the view's camera, about the instance's origin
};

struct FlipBook {                       // a flag: another mesh each moment, round and round
    std::vector<MeshId> meshes;
    float meshes_per_second = 0;
};

struct RigidMotion {                    // the whole mesh moved: windmills, gates, boats
    std::vector<core::Affine> frames;
    float frames_per_second = 0;
    bool waits_for_trigger = false;     // starts when the game says so; else runs from the scene's start, round and round
    bool ends_as_it_begins = false;     // the last frame is the first again: round and round it would stand there for a frame
    struct Part {
        int first_frame = 0, frame_count = 0;
    };
    std::vector<Part> parts;            // named stretches of the frames, by number
};

struct Model {
    std::string name;
    core::NameHash hash;                // of the nearest LOD's name
    std::vector<ModelLod> lods;         // nearest first; the first whose smallest_size is not above the size it is seen at is drawn
    float radius = 0;                   // about the instance's origin: what seen_size takes (with the margin the game adds to it)
    core::Aabb bounds;                  // of all LODs, in the model's space
    FlipBook flip_book;                 // empty for nearly all
    RigidMotion motion;                 // empty for nearly all
};

} // namespace world
