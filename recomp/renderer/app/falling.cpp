#include "app/falling.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace app {
namespace {

// Three numbers of 0..1 that belong to drop i.
core::Vec3 dice(std::uint32_t i)
{
    auto next = [&i] {
        i += 0x9E3779B9u;
        std::uint32_t h = i;
        h = (h ^ h >> 16) * 0x21F0AAADu;
        h = (h ^ h >> 15) * 0x735A2D97u;
        return static_cast<float>((h ^ h >> 15) >> 8) / 16777216.0f;
    };
    i *= 3;
    const float x = next(), y = next(), z = next();
    return {x, y, z};
}

float wrapped(double at, double size) { return static_cast<float>(at - std::floor(at / size) * size); }

struct Kind {
    int most;                                           // drops at strength 1
    float box;                                          // metres, each way
    core::Vec3 velocity;
    float sway;                                         // metres to either side
    core::Vec2 size;
    core::Vec4 colour;
    bool long_drops;
};
constexpr Kind kRain{2200, 26, {0.8f, 0.4f, -11}, 0, {0.014f, 0.55f}, {0.85f, 0.9f, 1, 0.35f}, true};
constexpr Kind kSnow{2600, 24, {0.6f, 0.3f, -1.3f}, 0.25f, {0.045f, 0.045f}, {1.1f, 1.1f, 1.15f, 0.9f}, false};

render::ParticleBatch fall(const Kind &kind, world::TextureRef texture, core::Vec3 camera, float strength, double seconds, double step)
{
    render::ParticleBatch batch;
    batch.texture = texture;
    batch.order = 100;
    const int count = static_cast<int>(static_cast<float>(kind.most) * std::clamp(strength, 0.0f, 1.0f));
    batch.particles.reserve(static_cast<std::size_t>(count));
    const core::Vec3 low = camera - core::Vec3{1, 1, 1} * (kind.box / 2);
    for (int i = 0; i < count; ++i) {
        const core::Vec3 own = dice(static_cast<std::uint32_t>(i));
        const float pace = 0.8f + own.x * 0.4f;         // no two fall alike
        const core::Vec3 v = kind.velocity * pace;
        auto place = [&](double own_part, float speed, float corner) { return corner + wrapped(own_part * kind.box + speed * seconds - corner, kind.box); };
        render::Particle p;
        p.position = {place(own.x, v.x, low.x), place(own.y, v.y, low.y), place(own.z, v.z, low.z)};
        p.previous_position = p.position - v * static_cast<float>(step);
        if (kind.sway > 0) {
            auto sway = [&](double t) { return core::Vec3{static_cast<float>(std::sin(t * 1.7 + own.y * 40)), static_cast<float>(std::sin(t * 1.3 + own.z * 40)), 0} * kind.sway; };
            p.position += sway(seconds);
            p.previous_position += sway(seconds - step);
        }
        p.size = p.previous_size = kind.size * pace;
        p.colour = p.previous_colour = kind.colour;
        if (kind.long_drops) p.along = core::normalize(v);
        batch.particles.push_back(p);
    }
    return batch;
}

} // namespace

void add_falling(std::vector<render::ParticleBatch> &batches, const FallingLook &look, core::Vec3 camera, float rain, float snow, double seconds, double step)
{
    if (rain > 0 && look.drop.valid()) batches.push_back(fall(kRain, look.drop, camera, rain, seconds, step));
    if (snow > 0 && look.flake.valid()) batches.push_back(fall(kSnow, look.flake, camera, snow, seconds, step));
}

} // namespace app
