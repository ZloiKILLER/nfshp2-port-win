#include "app/test/made_up.h"

#include <cmath>

namespace made_up {
namespace {

// The middle of the road, `at` metres from the start, and the way it goes there. The far straight lies on a hill.
core::Vec3 middle(float at, float &heading)
{
    const float turn = core::kPi * kRadius;
    if (at < kStraight) return heading = 0, core::Vec3{at, 0, 0};
    at -= kStraight;
    if (at < turn) return heading = at / kRadius, core::Vec3{kStraight + kRadius * std::sin(heading), kRadius - kRadius * std::cos(heading), 0};
    at -= turn;
    if (at < kStraight) return heading = core::kPi, core::Vec3{kStraight - at, 2 * kRadius, 6 * std::pow(std::sin(at / kStraight * core::kPi), 2.0f)};
    at -= kStraight;
    heading = core::kPi + at / kRadius;
    return {kRadius * std::sin(heading), kRadius - kRadius * std::cos(heading), 0};
}

} // namespace

std::vector<world::GroundTriangle> oval()
{
    std::vector<world::GroundTriangle> out;
    const float round = 2 * kStraight + 2 * core::kPi * kRadius;
    constexpr int kPieces = 300;
    constexpr float kEdges[] = {-14, -6, 6, 14};        // grass, asphalt, grass
    for (int i = 0; i < kPieces; ++i)
        for (int lane = 0; lane < 3; ++lane) {
            core::Vec3 p[4];
            for (int k = 0; k < 4; ++k) {
                float heading;
                const float at = round * static_cast<float>((i + (k & 1)) % kPieces) / kPieces;
                const core::Vec3 m = middle(at, heading);
                p[k] = m + core::Vec3{-std::sin(heading), std::cos(heading), 0} * kEdges[lane + (k >> 1)];
            }
            const std::uint8_t kind = lane == 1 ? 1 : 6;
            out.push_back({{p[0], p[1], p[3]}, kind});
            out.push_back({{p[0], p[3], p[2]}, kind});
        }
    return out;
}

core::Affine start()
{
    core::Affine a;
    a.origin = {40, 2, 0.3f};
    return a;
}

std::unique_ptr<app::StagedTrack> track()
{
    auto t = std::make_unique<app::StagedTrack>();
    t->scene.number = 7;
    t->scene.name = "OVAL";
    for (int i = 0; i < 3; ++i) {
        world::StartPlace place;
        place.place = i;
        place.pose = core::translation({40 - 8.0f * static_cast<float>(i), i % 2 ? -2.5f : 2.5f, 0.2f});
        t->scene.start_grid.push_back(place);
    }
    t->scene.sky.emplace();
    t->library = world::LibraryId{5};
    t->ground = app::GroundMap(oval());
    t->road = app::find_road(t->ground, start());
    t->plan = app::SpeedPlan(t->road);
    return t;
}

std::unique_ptr<app::StagedCar> car(const char *name)
{
    auto c = std::make_unique<app::StagedCar>();
    world::CarModel &m = c->model;
    m.name = name;
    world::Model body, wheel;
    body.bounds = {{-2, -0.9f, 0.2f}, {2, 0.9f, 1.2f}};
    body.radius = 2.4f;
    body.lods = {{world::MeshId{0}, 0.1f}, {world::MeshId{1}, 0.01f}};
    wheel.bounds = {{-0.3f, -0.1f, -0.3f}, {0.3f, 0.1f, 0.3f}};
    wheel.radius = 0.3f;
    wheel.lods = {{world::MeshId{2}, 0}};
    m.assets.models = {body, wheel};
    m.bounds = body.bounds;
    m.parts.push_back({world::CarPartKind::body, 0, world::ModelId{0}, {}, -1});
    m.parts.push_back({world::CarPartKind::dashboard, 0, world::ModelId{0}, {}, -1});
    for (int i = 0; i < 4; ++i) {
        const bool front = i < 2, left = i == 0 || i == 3;
        m.wheels[static_cast<std::size_t>(i)] = {{front ? 1.25f : -1.25f, left ? 0.8f : -0.8f, 0.3f}, 0.3f, 0.2f, 0};
        const core::Affine rest = core::translation(m.wheels[static_cast<std::size_t>(i)].position) * (left ? core::rotation_z(core::kPi) : core::Affine());
        m.parts.push_back({world::CarPartKind::wheel, i, world::ModelId{1}, rest, -1});
        m.parts.push_back({world::CarPartKind::wheel_blur, i, world::ModelId{1}, rest, -1});
    }
    m.skins.resize(3);
    for (std::uint32_t i = 0; i < 3; ++i) m.skins[i].look.textures[static_cast<std::size_t>(world::TextureSlot::skin)] = {{}, world::TextureId{10 + i}};
    m.lamps.push_back({world::TextureSlot::brakelight_left, {world::TextureId{20}, world::TextureId{21}, world::TextureId{22}}});
    c->library = world::LibraryId{static_cast<std::uint32_t>(name[0])};
    c->shape = app::shape_of(m);
    return c;
}

} // namespace made_up
