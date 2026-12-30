#include <algorithm>
#include <cmath>
#include <set>

#include "checks.h"
#include "core/testing.h"
#include "import/world/fog_curve.h"
#include "import/world/ground.h"

namespace {

struct RoadOnGround {
    int places = 0, with_ground = 0, close = 0;         // within a hand's breadth
};

// The middles of some of the road's triangles against the ground cars drive on. The file also has roads of other tracks nearby, seen from
// afar and without ground.
RoadOnGround road_on_ground(const world::TrackScene &scene, const disc::GroundHeight &ground)
{
    RoadOnGround road;
    for (const world::Instance &instance : scene.instances) {
        const world::Mesh &mesh = scene.assets[scene.assets[instance.model].lods.front().mesh];
        for (const world::Submesh &s : mesh.submeshes) {
            if (scene.assets[s.material].kind != world::MaterialClass::road) continue;
            for (std::size_t i = s.first_index; i < std::size_t{s.first_index} + s.index_count; i += 3 * 16) {          // some of them
                core::Vec3 middle;
                for (std::size_t k = 0; k < 3; ++k) middle += instance.current.point(mesh.vertices[mesh.indices[i + k]].position) * (1.0f / 3);
                const std::optional<float> z = ground.at({middle.x, middle.y}, middle.z);
                ++road.places;
                road.with_ground += z.has_value();
                road.close += z && std::abs(*z - middle.z) < 0.1f;
            }
        }
    }
    return road;
}

} // namespace

void check_surroundings(const world::TrackScene &scene, const disc::TrackReport &report)
{
    CHECK(!scene.name.empty());
    CHECK(report.other_weather == 0 && report.missing_motions == 0 && report.hole_in_levels == 0);

    const disc::GroundHeight ground(scene.ground);
    CHECK(report.start_places_off_ground == 0);
    if (CHECK(scene.start_grid.size() == 8)) {
        const core::Affine &first = scene.start_grid[0].pose;
        for (const world::StartPlace &p : scene.start_grid) {
            CHECK(core::testing::near(core::length(p.pose.x), 1) && core::testing::near(core::determinant(p.pose), 1));
            CHECK(core::dot(p.pose.x, first.x) > 0.9f && core::length(p.pose.origin - first.origin) < 60);
        }
        // the grid is behind the line: whoever starts last is the farthest back
        CHECK(core::dot(scene.start_grid[7].pose.origin - first.origin, first.x) < 0);
    }
    const RoadOnGround road = road_on_ground(scene, ground);
    const bool lies = road.with_ground * 4 > road.places && road.close * 100 >= road.with_ground * 99;
    if (!CHECK(lies)) std::printf("  of %d places of the road %d have ground, %d of them close to it\n", road.places, road.with_ground, road.close);

    CHECK(!scene.zones.empty() && !scene.sections.empty());
    for (const world::Zone &z : scene.zones) CHECK(z.outline.size() >= 3);

    CHECK(std::any_of(scene.weather.begin(), scene.weather.end(), [](const world::WeatherRegion &r) { return r.radius == r.falloff_start; }));
    for (const world::WeatherRegion &r : scene.weather)
        CHECK(r.radius > 0 && r.falloff_start <= r.radius && r.intensity >= 0 && r.fog.start > 0 && r.fog.full > r.fog.start && r.fog.power > 1);
    const bool overcast = scene.name.find("Overcast") != std::string::npos;
    CHECK(scene.sun.present && scene.sun.layers.size() == (overcast ? 0u : 4u));
    CHECK(core::testing::near(scene.sun.spot.x, 16.0 / 384, 1e-5) && core::testing::near(scene.sun.spot.y, 16.0 / 444, 1e-5));            // the game counts 32 x 32 of its pixels
    for (const world::SunLayer &l : scene.sun.layers) {
        CHECK(l.texture.index < scene.assets.textures.size() && l.size.x > 0 && l.size.y > 0);
        CHECK(l.behind_all == (&l == scene.sun.layers.data()));
        CHECK(core::length(l.offset) < 0.15f);         // parts of the picture's height
        const world::TextureId soft = l.texture_past_white;                      // the Mediterranean's disc has one more
        const bool disc = scene.assets.textures[l.texture.index].light_source == world::LightSource::sun;
        CHECK(soft.valid() == (disc && scene.number / 10 == 3));
        if (soft.valid()) CHECK(scene.assets.textures[soft.index].light_source == world::LightSource::sun && !scene.assets.textures[soft.index].rgba.empty());
    }
    for (const world::TrackLight &l : scene.lights) CHECK(l.reach >= l.fade_start && l.colour.x >= 0 && l.colour.x <= 2);
    CHECK(!scene.lights.empty() && !scene.markers.empty() && !scene.cameras.empty() && !scene.sounds.loops.empty());
    for (const world::Marker &m : scene.markers) CHECK(!m.name.empty());
    for (const world::CameraHint &c : scene.cameras) CHECK(c.camera.fov_y > 0.01f && c.camera.fov_y < 2 && core::testing::near(core::length(c.camera.forward), 1));
}

void check_flags(const world::TrackScene &scene)
{
    std::set<float> starts;
    int apart = 0, flags = 0;
    for (const world::Instance &i : scene.instances) {
        const world::Model &model = scene.assets[i.model];
        const bool flag = !model.flip_book.meshes.empty();
        flags += flag, apart += i.ahead_seconds != 0;
        CHECK(flag || i.ahead_seconds == 0);
        CHECK(i.ahead_seconds >= 0 && i.ahead_seconds < 256.0f / 60);
        if (flag) starts.insert(i.ahead_seconds);
    }
    if (scene.number < 61) return CHECK(apart == 0), void();
    CHECK(flags == 14 && starts.size() >= 12);
}

void check_fog()
{
    // The forest's fog begins right before the car, not beyond the next bend: seen in pictures of the game.
    const disc::FogCurve forest = disc::fog_curve(125);
    CHECK(forest.start > 7 && forest.start < 9 && forest.full > 1500 && forest.full < 1900);
    CHECK(disc::distance_of_step(0) > 3.9f && disc::distance_of_step(0) < 4.1f);
    for (float first : {-1450.0f, -1000.0f, -550.0f, 0.0f, 100.0f, 125.0f}) {     // below 0: the Heavy Fog cheat, whose fog breathes
        const disc::FogCurve curve = disc::fog_curve(first);
        const world::Fog fog{{}, 1, curve.start, curve.full, curve.power};
        double most = 0, at = 0;
        for (int step = 0; step < 256; ++step) {
            const float ahead = disc::distance_of_step(step);
            const double off = std::abs(world::fog_cover(fog, ahead) - disc::fog_of_step(first, step));
            if (off > most) most = off, at = ahead;
        }
        std::printf("fog from step %.0f: %.1f to %.0f m, power %.2f; the most it is off the game's 256 values: %.4f of the fog, %.0f m ahead\n", first, curve.start, curve.full,
                    curve.power, most, at);
        CHECK(most < 0.031);
        CHECK(world::fog_cover(fog, 1e6f) == 1);
        if (first >= 0) CHECK(world::fog_cover(fog, curve.start * 0.99f) == 0);
        else CHECK(world::fog_cover(fog, 1) > 0.15f && world::fog_cover(fog, 1) == world::fog_cover(fog, 3.9f));               // no thinner right before the camera
    }
}
