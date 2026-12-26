// Photo Mode's camera goes round a standing car on a ring of its own. Here it is kept out of the ground: under the road, inside a slope beside
// it, behind the wall of a tunnel; and so far over the road that the picture's lower edge does not cut it. The ground is the one that is drawn:
// the game's own, for its cars, ends beside the road.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/geometry.h"
#include "core/math.h"
#include "world/track.h"

namespace app {

// Roads, slopes, rocks and tunnels as they are drawn. No trees, houses and things, and nothing one can see through.
class SeenGround {
public:
    using Face = std::array<core::Vec3, 3>;             // counter-clockwise seen from its front

    SeenGround() = default;
    explicit SeenGround(const world::TrackScene &scene);        // its meshes must still have their vertices
    std::vector<Face> within(const core::Aabb &box) const;      // all that may reach into it
    std::size_t bytes() const { return points_.size() * sizeof(core::Vec3) + corners_.size() * 4 + pieces_.size() * sizeof(Piece); }

private:
    struct Piece {
        core::Aabb bounds;
        std::uint32_t first = 0, count = 0;             // of corners_
    };
    std::vector<core::Vec3> points_;
    std::vector<std::uint32_t> corners_;                // of points_, three a face
    std::vector<Piece> pieces_;
};

// A place on the ring, in the car's own space (x forward, y left, z up): turn from x towards y, tilt upwards, radians; radius in metres.
struct Orbit {
    float turn = 0, tilt = 0, radius = 5;
    friend bool operator==(const Orbit &, const Orbit &) = default;
};

class OrbitGuard {
public:
    static constexpr float kAngleStep = 2 * core::kPi / 65536;                  // the game's angles: a tilt given back is a whole number of them
    static constexpr float kLowest = 388 * kAngleStep, kHighest = 16160 * kAngleStep;           // the ring's own limits, 2 and 89 degrees
    static constexpr float kNearest = 3, kFarthest = 9;

    void stand(const SeenGround &ground, const core::Affine &car);              // the car stands here; its origin is on the road under it
    void screen(float wide);                            // the picture's width over its height
    void forget() { fresh_ = true; }                    // the next place asked for is the first

    // asked: where the camera goes from the last place given, by what the player does. tilted, zoomed: he means the height, the distance.
    // Back: the nearest place that is clear of the ground. Where the ground had it go higher or nearer than he wanted, it comes back as he
    // turns on, never by itself. Where no place is clear, it is as asked.
    Orbit keep(Orbit asked, bool tilted, bool zoomed);

    bool clear(const Orbit &o);                         // of the ground
    std::size_t faces() const { return faces_.size(); }

private:
    struct Face {
        SeenGround::Face at;
        core::Vec3 normal;                              // length 1
        float up = 0;                                   // how much it faces up in the world, -1..1
        core::Aabb box;
    };
    void look(float turn);                              // fan_ for this turn
    bool behind(core::Vec3 eye) const;
    bool cut(const Orbit &o, core::Vec3 eye) const;
    struct Between {
        bool covered = false;                           // the next surface over it is ground, seen from below
        bool stands = false;                            // there is ground not far under it
    };
    Between around(core::Vec3 eye) const;
    Orbit nearest_clear(const Orbit &o);

    std::vector<Face> faces_;                           // in the car's space
    std::vector<Face> fan_;                             // those the camera can meet at one turn: x outwards, y to the side
    core::Vec3 world_up_, fan_up_;                      // in either space
    float fan_turn_ = 0;
    bool fan_made_ = false;
    float half_wide_ = 0.76f;                           // of the picture, a metre before the camera: of 2.4 to 1 until screen() tells

    Orbit wish_, shown_;
    bool fresh_ = true;
};

} // namespace app
