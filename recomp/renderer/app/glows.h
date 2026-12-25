// The glow of lamps: a tunnel's, a car's headlights and brake lights. A square picture over the lamp, facing the camera, the brighter
// and larger the more the lamp faces it.
#pragma once
#include <array>
#include <vector>

#include "core/math.h"
#include "render/frame.h"
#include "world/camera.h"
#include "world/car.h"
#include "world/track.h"

namespace app {

constexpr int kGlowOrder = 6;            // render::ParticleBatch::order: that of the three pictures on the disc, and of the smoke's

struct GlowEyes {                       // where they are seen from, at both moments
    world::Camera previous, current;
    float half_picture = 0;             // metres that half the picture's height covers a metre ahead, for a view that goes by another one's; 0: its own
};

class Glows {
public:
    using Pictures = std::array<world::TextureRef, world::kGlowPictureCount>;           // by world::GlowPicture

    Glows(const world::TrackScene &track, world::LibraryId library, const GlowEyes &eyes);
    Glows(const Pictures &pictures, const GlowEyes &eyes);

    // type and flags: world::LightFlare's. The lamp's place at both moments. A type nobody knows gives nothing.
    void add(int type, int flags, core::Vec3 previous_position, core::Vec3 position, core::Vec3 previous_direction, core::Vec3 direction, float strength = 1);
    void add(const std::vector<world::LightFlare> &lamps);
    // Those of its lamps that are on.
    void add(const world::CarModel &car, const core::Affine &previous, const core::Affine &current, bool headlights, bool brakelights);

    void give(std::vector<render::ParticleBatch> &batches);

private:
    GlowEyes eyes_;
    std::array<render::ParticleBatch, 2 * world::kGlowPictureCount> batches_;  // by world::GlowPicture: cut by what is before them, then those that fade
};

} // namespace app
