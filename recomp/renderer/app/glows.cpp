#include "app/glows.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <utility>

namespace app {
namespace {

using world::GlowPicture;

// One picture of a lamp's glow. low and high: turned away from the camera, turned to it.
struct Glow {
    float size_low, size_high;          // half of it, as a part of half the picture's height
    core::Vec4 colour_low, colour_high;
    float power;                        // of the cosine between the lamp's direction and the camera
    float towards_camera;               // metres it stands before the lamp
    float near, far;                    // metres that half the picture's height covers there: nearer and farther lamps look no larger, no smaller
    GlowPicture picture;
    bool fades = false;                 // where it meets a surface (kFade), else it is cut there. A car's glow stands 0.2 m before
                                        // its lamp: faded, half of it was lost to the body behind, on each car another part
};
constexpr float kFade = 0.5f;           // metres
constexpr core::Vec4 kNone{0, 0, 0, 0};
constexpr Glow kHeadlightInner{0, 0.3333f, kNone, {0.781f, 0.9375f, 1.328f, 0.625f}, 1.45f, 0.8f, 1.92f, 2.88f, GlowPicture::inner};
constexpr Glow kHeadlightOuter{0.1458f, 0.1458f, kNone, {0.781f, 0.9375f, 1.094f, 0.156f}, 3, 0.8f, 1.92f, 2.88f, GlowPicture::outer};
constexpr Glow kHeadlight[] = {kHeadlightInner, kHeadlightOuter};
constexpr Glow kBrakelight[] = {{0.1042f, 0.1563f, kNone, {1, 0, 0, 0.625f}, 1, 0.2f, 1.92f, 3.84f, GlowPicture::glow}};
constexpr Glow kReverselight[] = {{0.1042f, 0.1042f, kNone, {2, 2, 2, 1}, 1.2f, 0.2f, 0.96f, 1.92f, GlowPicture::glow}};
constexpr Glow kPlain[] = {{0.1042f, 0.1042f, kNone, {1, 1, 1, 1}, 1, 0.2f, 0.96f, 1.92f, GlowPicture::glow}};
constexpr Glow kCopRed[] = {{0.1563f, 0.2083f, {1, 0.5f, 0.5f, 0.375f}, {1, 0.5f, 0.5f, 1}, 1, 1, 1.92f, 3.84f, GlowPicture::inner}};
constexpr Glow kCopBlue[] = {{0.1563f, 0.2083f, {0.5f, 0.5f, 1, 0.375f}, {0.5f, 0.5f, 1, 1}, 1, 1, 1.92f, 3.84f, GlowPicture::inner}};
constexpr Glow kCopWhite[] = {{0.1563f, 0.2083f, {1, 1, 1, 0.25f}, {1, 1, 1, 1}, 1, 1, 1.92f, 3.84f, GlowPicture::inner}};
constexpr Glow kTunnel[] = {{0.1563f, 0.2604f, {0.859f, 0.781f, 0.586f, 0.75f}, {0.859f, 0.781f, 0.586f, 0.859f}, 1, 4, 0.192f, 19.2f, GlowPicture::glow, true}};         // the ceiling does not cut it off
constexpr std::array<std::span<const Glow>, 10> kTypes{kHeadlight, kBrakelight, kReverselight, kPlain, kCopRed, kCopBlue, kCopWhite, kHeadlight, kHeadlight, kTunnel};
constexpr int kSeenFromBothSides = 1;                   // of the flags
constexpr float kLeastFacing = 0.01f;

struct Seen {
    core::Vec3 position;
    core::Vec4 colour;
    float size = 0;
};

Seen seen(const Glow &g, const world::Camera &eye, float half_picture_there, core::Vec3 position, core::Vec3 direction, bool both_sides, float strength)
{
    const core::Vec3 to_eye = core::normalize(eye.position - position);
    const float along = core::dot(to_eye, direction), facing = both_sides ? std::abs(along) : along;
    const float s = std::clamp(core::quick_power(std::max(facing, kLeastFacing), g.power) * strength, 0.0f, 1.0f);
    const float ahead = core::dot(position - eye.position, core::normalize(eye.forward));
    const float half_picture = ahead * (half_picture_there > 0 ? half_picture_there : std::tan(eye.fov_y * 0.5f));              // metres
    return {position + to_eye * g.towards_camera, core::lerp(g.colour_low, g.colour_high, s), 2 * std::lerp(g.size_low, g.size_high, s) * std::clamp(half_picture, g.near, g.far)};
}

} // namespace

Glows::Glows(const world::TrackScene &track, world::LibraryId library, const GlowEyes &eyes)
    : Glows(Pictures{{{library, track.glow_textures[0]}, {library, track.glow_textures[1]}, {library, track.glow_textures[2]}}}, eyes)
{
}

Glows::Glows(const Pictures &pictures, const GlowEyes &eyes) : eyes_(eyes)
{
    for (std::size_t i = 0; i < batches_.size(); ++i) {
        batches_[i].texture = pictures[i % pictures.size()];
        batches_[i].blend = render::Blend::add;
        batches_[i].order = kGlowOrder;
        batches_[i].around_clouds = true;
        batches_[i].soft_depth = i < pictures.size() ? 0 : kFade;
    }
}

void Glows::add(int type, int flags, core::Vec3 previous_position, core::Vec3 position, core::Vec3 previous_direction, core::Vec3 direction, float strength)
{
    if (type < 0 || static_cast<std::size_t>(type) >= kTypes.size()) return;
    const bool both_sides = (flags & kSeenFromBothSides) != 0;
    for (const Glow &g : kTypes[static_cast<std::size_t>(type)]) {
        const Seen before = seen(g, eyes_.previous, eyes_.half_picture, previous_position, previous_direction, both_sides, strength), now = seen(g, eyes_.current, eyes_.half_picture, position, direction, both_sides, strength);
        if ((before.size <= 0 || before.colour.w <= 0) && (now.size <= 0 || now.colour.w <= 0)) continue;
        render::Particle p;
        p.previous_position = before.position;
        p.position = now.position;
        p.previous_size = {before.size, before.size};
        p.size = {now.size, now.size};
        p.previous_colour = before.colour;
        p.colour = now.colour;
        batches_[static_cast<std::size_t>(g.picture) + (g.fades ? world::kGlowPictureCount : 0)].particles.push_back(p);
    }
}

void Glows::add(const std::vector<world::LightFlare> &lamps)
{
    for (const world::LightFlare &l : lamps)
        if (l.enabled) add(l.type, l.flags, l.position, l.position, l.direction, l.direction);
}

void Glows::add(const world::CarModel &car, const core::Affine &previous, const core::Affine &current, bool headlights, bool brakelights)
{
    for (const world::CarLight &l : car.lights) {
        const bool on = (l.kind == world::CarLightKind::headlight && headlights) || (l.kind == world::CarLightKind::brakelight && brakelights);
        if (on) add(l.type, l.flags, previous.point(l.position), current.point(l.position), previous.direction(l.direction), current.direction(l.direction));
    }
}

void Glows::give(std::vector<render::ParticleBatch> &batches)
{
    for (render::ParticleBatch &b : batches_)
        if (!b.particles.empty() && b.texture.valid()) batches.push_back(std::move(b));
}

} // namespace app
