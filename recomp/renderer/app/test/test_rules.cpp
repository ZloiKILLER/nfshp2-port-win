#include <algorithm>
#include <cmath>

#include "app/falling.h"
#include "app/glows.h"
#include "app/light_rules.h"
#include "app/test/parts.h"
#include "app/tyre_marks.h"
#include "app/weather_rules.h"
#include "core/testing.h"

using core::testing::near;

namespace {

world::TrackLight light(world::TrackLightKind kind, core::Vec3 at, core::Vec3 colour, float fade_start, float reach, bool adds = false, float intensity = 1)
{
    world::TrackLight l;
    l.kind = kind;
    l.position = at;
    l.colour = colour;
    l.fade_start = fade_start;
    l.reach = reach;
    l.ambient_adds = adds;
    l.intensity = intensity;
    return l;
}

void test_light()
{
    using world::TrackLightKind;
    world::TrackScene track;
    world::LightRig rig = app::light_at(track, {0, 0, 0});
    CHECK(near(rig.ambient.x, 0.664, 1e-3) && rig.sunlight == 1);          // no light anywhere: the game's own grey
    CHECK(rig.lights[0].direction.x < 0 && rig.lights[0].direction.z > 0 && near(core::length(rig.lights[0].direction), 1));
    CHECK(rig.lights[1].colour == core::Vec3{});

    track.lights.push_back(light(TrackLightKind::ambient, {0, 0, 0}, {0.5f, 0.5f, 0.6f}, 1000, 1000));
    track.lights.push_back(light(TrackLightKind::ambient, {100, 0, 0}, {0.1f, 0.1f, 0.1f}, 10, 30, true, 0));           // a tunnel
    track.lights.push_back(light(TrackLightKind::lamp, {100, 0, 5}, {1, 0.8f, 0.6f}, 4, 10));
    rig = app::light_at(track, {0, 0, 0});
    CHECK(near(rig.ambient.x, 0.5) && near(rig.ambient.z, 0.6) && rig.sunlight == 1);
    rig = app::light_at(track, {100, 0, 0});            // in its middle
    CHECK(near(rig.ambient.x, 0.1) && rig.sunlight == 0);
    CHECK(near(rig.lights[0].colour.x, 0.625 * 0.7));   // the daylight never goes out
    const double lamp = 1 - (25.0 - 16.0) / (100.0 - 16.0);
    CHECK(near(rig.lights[1].colour.x, lamp) && rig.lights[1].colour.z == 0 && near(rig.lights[1].direction.z, 1));

    track.sun.present = true;
    track.sun.shadow_position = {-9000, 0, 9000};
    CHECK(app::shadow_light(track, {0, 0, 0}) == track.sun.shadow_position);
    track.sun.shadow_position = {-9000, 0, 100};        // a low one is lifted
    const core::Vec3 lifted = app::shadow_light(track, {0, 0, 0});
    CHECK(near(std::atan2(lifted.z, -lifted.x) / core::kDegree, 25.27, 0.01) && near(lifted.y, 0, 1e-3));

    // under a tunnel's roof there is none of the sun's shadow; under a bridge, which has no tunnel lamps near, all of it
    CHECK(app::sun_in_tunnel(0.35f, 1, 5) == 0 && app::sun_in_tunnel(0.35f, 1, 69) == 0);
    CHECK(app::sun_in_tunnel(0.7f, 0, 5) == 0.7f && app::sun_in_tunnel(0.7f, 1, 180) == 0.7f);
    CHECK(near(app::sun_in_tunnel(0.7f, 0.5f, 5), 0.35) && near(app::sun_in_tunnel(0.7f, 1, 100), 0.35));                // it comes and goes smoothly
    CHECK(app::roofed_by_light(0.7f) == 1 && app::roofed_by_light(1) == 0);
    // a car's shadow is gone ten metres past its middle, a lorry's farther
    CHECK(near(app::shadow_reach({{-2.2f, -0.9f, 0}, {2.2f, 0.9f, 1.2f}}), 10) && app::shadow_reach({{-6, -1.3f, 0}, {6, 1.3f, 3.5f}}) > 18);
}

world::WeatherRegion fog(core::Vec3 at, float start, float radius, float intensity, float red, float full)
{
    world::WeatherRegion r;
    r.kind = world::WeatherKind::fog;
    r.position = at;
    r.falloff_start = start;
    r.radius = radius;
    r.intensity = intensity;
    r.fog = {.colour = {red, 0.5f, 0.5f}, .amount = 1, .start = 10, .full = full, .power = 1};
    return r;
}

void test_weather()
{
    world::TrackScene track;
    track.fog.amount = 0.25f;
    CHECK(near(app::weather_at(track, {}).fog.amount, 0.25));           // where no region is near
    track.weather.push_back(fog({0, 0, 0}, 1000, 1000, 0.4f, 0.2f, 900));               // the ground tone
    track.weather.push_back(fog({0, 0, 0}, 50, 100, 0.8f, 0.6f, 300));
    app::Weather w = app::weather_at(track, {0, 0, 0});
    CHECK(near(w.fog.amount, 0.8) && near(w.fog.colour.x, 0.6) && near(w.fog.full, 300, 1e-3));
    w = app::weather_at(track, {500, 0, 0});
    CHECK(near(w.fog.amount, 0.4) && near(w.fog.colour.x, 0.2) && near(w.fog.full, 900, 1e-3));
    float before = app::weather_at(track, {49, 0, 0}).fog.amount;
    for (float x = 50; x < 110; x += 0.5f) {            // no step on the way out
        const float now = app::weather_at(track, {x, 0, 0}).fog.amount;
        CHECK(now <= before + 1e-6f && before - now < 0.01f);
        before = now;
    }
    world::WeatherRegion rain = fog({0, 0, 0}, 5, 10, 0.7f, 0, 1);
    rain.kind = world::WeatherKind::rain;
    track.weather.push_back(rain);
    CHECK(near(app::weather_at(track, {0, 0, 0}).rain, 0.7) && app::weather_at(track, {50, 0, 0}).rain == 0);

    CHECK(app::choose_weather(w, 0).fog.amount == w.fog.amount);
    CHECK(app::choose_weather(w, 1).fog.amount == 0);
    for (int i = 0; i < app::weather_choices(); ++i) {
        const app::Weather c = app::choose_weather(w, i);
        CHECK(app::weather_name(i)[0] != 0 && c.fog.start > 0 && c.fog.full > c.fog.start);
    }
}

void test_falling()
{
    const app::FallingLook look{{world::LibraryId{1}, world::TextureId{0}}, {world::LibraryId{1}, world::TextureId{1}}};
    std::vector<render::ParticleBatch> batches;
    app::add_falling(batches, look, {}, 0, 0, 1, 1 / 60.0);
    CHECK(batches.empty());
    const core::Vec3 camera{1000, -500, 40};
    app::add_falling(batches, look, camera, 1, 1, 100, 1 / 60.0);
    CHECK(batches.size() == 2);
    core::Vec3 mean;
    for (const render::Particle &p : batches[0].particles) {
        const core::Vec3 from = p.position - camera;
        CHECK(std::abs(from.x) <= 13.01f && std::abs(from.y) <= 13.01f && std::abs(from.z) <= 13.01f);
        CHECK(p.position.z < p.previous_position.z && core::length(p.position - p.previous_position) < 0.4f);
        mean += from * (1.0f / static_cast<float>(batches[0].particles.size()));
    }
    CHECK(core::length(mean) < 1);                      // all round, not on one side
    // A drop is where it was one step before.
    std::vector<render::ParticleBatch> later;
    app::add_falling(later, look, camera, 1, 0, 100 + 1 / 60.0, 1 / 60.0);
    int kept = 0;
    for (std::size_t i = 0; i < later[0].particles.size(); ++i)
        kept += core::length(later[0].particles[i].previous_position - batches[0].particles[i].position) < 0.01f ? 1 : 0;
    CHECK(kept > static_cast<int>(later[0].particles.size()) * 9 / 10);                 // but for those that went round
}

// What the game itself takes for a mark, 0..1 (RenderSkids and SkidSet::Render).
double games_mark(int strength, double away, double view_h)
{
    const int size = static_cast<int>(view_h / away);
    if (size <= 4) return 0;
    const int lost = size >= 10 ? 0 : static_cast<int>(256 - (size - 4) * 256.0 / 6);
    return std::max(strength - lost, 0) / 255.0;
}

void test_tyre_marks()
{
    for (const float h : {355.0f, 312.0f, 180.0f}) {    // behind the car, the same with a wide view, the mirror
        for (const int strength : {255, 153, 76}) {
            const float full = static_cast<float>(strength) / 255;
            float before = full;
            double farthest = 0, games_farthest = 0;
            for (float away = 0.5f; away < 400; away += 0.1f) {
                const float seen = app::mark_seen(full, away, h);
                CHECK(seen >= 0 && seen <= before && before - seen < 0.01f);               // less and less, and no steps
                CHECK(std::abs(seen - games_mark(strength, away / 4, h)) < 0.22);            // the game's rule, four times as far
                before = seen;
                if (seen > 0) farthest = away;
                if (games_mark(strength, away, h) > 0) games_farthest = away;
            }
            CHECK(farthest > games_farthest * 3.9 && farthest < games_farthest * 4.6 && farthest <= app::marks_reach(h));
        }
        CHECK(app::mark_seen(1, 4 * h / 10 - 0.1f, h) == 1 && app::mark_seen(1, app::marks_reach(h) + 0.1f, h) == 0);
    }
    CHECK(near(app::marks_reach(312), 249.6, 0.1));
}

// A car's lamp is cut by the body, a tunnel's fades at its ceiling.
void test_glows()
{
    constexpr int kBrake = 1, kTunnelLamp = 9;
    app::GlowEyes eyes;
    eyes.previous.position = eyes.current.position = {-6, 0, 0};
    eyes.previous.forward = eyes.current.forward = {1, 0, 0};
    const auto given = [&](int type) {
        app::Glows glows(app::Glows::Pictures{{{world::LibraryId{1}, world::TextureId{0}}, {world::LibraryId{1}, world::TextureId{1}}, {world::LibraryId{1}, world::TextureId{2}}}}, eyes);
        glows.add(type, 0, {}, {}, {-1, 0, 0}, {-1, 0, 0});
        std::vector<render::ParticleBatch> batches;
        glows.give(batches);
        return batches;
    };
    const auto brake = given(kBrake), tunnel = given(kTunnelLamp);
    CHECK(brake.size() == 1 && tunnel.size() == 1);
    if (brake.size() != 1 || tunnel.size() != 1) return;
    CHECK(brake[0].soft_depth == 0 && tunnel[0].soft_depth > 0);
    CHECK((brake[0].texture == tunnel[0].texture));
}

} // namespace

void test_rules()
{
    test_light();
    test_weather();
    test_falling();
    test_tyre_marks();
    test_glows();
}
