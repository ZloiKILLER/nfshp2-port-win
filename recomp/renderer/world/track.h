// A track as the import gives it, for one direction of travel.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/geometry.h"
#include "core/math.h"
#include "core/name.h"
#include "world/assets.h"
#include "world/camera.h"
#include "world/environment.h"
#include "world/instance.h"
#include "world/soundscape.h"
#include "world/surface_ranks.h"

namespace world {

enum class Direction : std::uint8_t { forward, backward };

// Scenery is kept in sections; which are drawn goes by where the camera is (Visibility below).
struct Section {
    int number = 0;
    core::Aabb bounds;
    std::uint32_t first_instance = 0;   // in TrackScene::instances
    std::uint32_t instance_count = 0;
    // The data's own tree of boxes, for culling; node 0 is the root, no nodes: the section is one box.
    struct Node {
        core::Aabb bounds;
        std::vector<std::uint32_t> nodes;
        std::vector<std::uint32_t> instances;           // in TrackScene::instances
    };
    std::vector<Node> nodes;
};

// The camera's zone (the first whose outline holds its x and y) names the sections drawn. Sections 90 to 99 are drawn from every zone.
// Outside all zones the sections below 100 are drawn. Sections from 100 on are far stand-ins, only ever drawn when a zone names them.
struct Zone {
    int number = 0;
    core::Vec2 center;
    std::vector<core::Vec2> outline;
    std::vector<int> sections;          // section numbers
};

inline constexpr int kFirstEverywhereSection = 90;
inline constexpr int kFirstFarSection = 100;

// The surface cars drive on and run into, as triangles.
struct GroundTriangle {
    std::array<core::Vec3, 3> points;
    std::uint8_t terrain = 0;           // the game's number for asphalt, grass, water ...
    bool wall = false;                  // stands upright
    bool from_below = false;            // a ceiling: met from under it
    bool endless_up = false;            // a wall with no top
};

struct StartPlace {
    int place = 0;                      // 0: the first on the grid
    core::Affine pose;                  // x the way the car faces, the origin on the ground
};

struct Marker {                         // a named point of the track: start lines, split times
    std::string name;                   // empty if the name is not known
    core::NameHash hash;
    int param = 0;
    core::Vec3 position;                // z found on the ground
};

struct CameraHint {                     // a camera of the data's: a good look at the track, or a place to start a free camera from
    std::string name;
    Camera camera;
};

struct TrackScene {
    int number = 0;                     // 11 .. 66: the data's
    std::string name;
    Direction direction = Direction::forward;

    AssetLibrary assets;
    std::vector<Instance> instances;    // previous equals current; what belongs to the other direction is not here
    std::vector<Section> sections;
    std::vector<Zone> zones;
    std::vector<std::uint8_t> only_for_zones;           // by instance: not 0: a view of the whole track leaves it out, it is a far copy of what is there
    std::vector<std::uint8_t> in_place;                 // by instance: not 0: a piece of the world itself, road, slope, wall, not a thing put into it
    SurfaceRanks ranks;                 // of the instances' surfaces that lie in one plane

    std::optional<Instance> sky;        // not among the instances
    std::optional<Instance> reflection_sky;             // the sky as the reflection's faces show it; none: the same sky
    Sun sun;
    std::vector<WeatherRegion> weather;
    Fog fog;                            // where no region is near
    std::vector<TrackLight> lights;
    std::vector<LightFlare> flares;
    std::array<TextureId, kGlowPictureCount> glow_textures;             // by GlowPicture; those of the cars' lamps too
    TextureId shadow_texture;           // the ground shadow under objects that cast none of their own

    std::vector<GroundTriangle> ground;
    std::vector<StartPlace> start_grid; // by place
    std::vector<Marker> markers;
    std::vector<CameraHint> cameras;
    Soundscape sounds;
};

} // namespace world
