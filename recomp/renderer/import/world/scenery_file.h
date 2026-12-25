// The scenery sections of a track's file as they are written: kinds of things, where they stand, a tree of boxes over them.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/geometry.h"
#include "core/math.h"
#include "core/name.h"
#include "core/result.h"
#include "import/world/chunk_index.h"
#include "import/world/track_report.h"
#include "world/track.h"

namespace disc {

struct SceneryKind {
    struct Lod {
        core::NameHash model;           // none: this kind has no such level
        int smallest_pixels = 0;        // drawn while the thing is at least this many of the console's pixels big
        bool faces_camera = false;
        friend auto operator<=>(const Lod &, const Lod &) = default;
    };
    std::array<Lod, 3> lods;            // nearest first
    float radius = 0;
    friend auto operator<=>(const SceneryKind &, const SceneryKind &) = default;
};

enum SceneryBit : unsigned {
    kNotInSplitScreen = 0x1,            // left out there for speed alone: not heeded, two players see what one does
    kNotInReflection = 0x2,
    kNotBackward = 0x4,
    kNotForward = 0x8,
    kNeverDrawn = 0x10,
    kRaisedInReflection = 0x100,        // two metres
    kInPlace = 0x200,                   // the model's points are the world's already
};
inline constexpr unsigned kKnownSceneryBits = 0x31f;

struct SceneryPlace {
    std::size_t kind = 0;
    unsigned bits = 0;                  // SceneryBit
    core::Aabb box;                     // in whole metres
    core::Affine pose;
};

struct SceneryBox {
    core::Aabb box;
    std::vector<std::uint32_t> boxes, places;
};

struct SceneryFileSection {
    int number = 0;
    std::vector<SceneryKind> kinds;
    std::vector<SceneryPlace> places;
    std::vector<SceneryBox> tree;       // 0: the root
};

core::Result<std::vector<SceneryFileSection>> read_scenery_sections(const ChunkIndex &file, TrackReport &report);
core::Result<std::vector<world::Zone>> read_zones(const ChunkIndex &file);

} // namespace disc
