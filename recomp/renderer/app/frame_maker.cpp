#include "app/frame_maker.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "app/glows.h"
#include "app/light_rules.h"
#include "render/visibility.h"

namespace app {
namespace {

using render::ReflectionFace;

constexpr std::uint64_t kSkyId = 1, kReflectedSkyId = 2;
constexpr float kReflectionHeight = 0.95f;              // of the point a car's surroundings are seen from, metres

void clear(render::Frame &f)
{
    f.views.clear();
    f.instances.clear();
    f.light_rigs.clear();
    f.looks.clear();
    f.bones.clear();
    f.shadows.clear();
    f.side_mirrors.clear();
    f.ground_shades.clear();
    f.particles.clear();
    f.world_triangles.clear();
    f.quads.clear();
    f.sun = {};
    f.effects = {};
    f.scenery = {};
}

std::uint32_t add_rig(render::Frame &f, const world::LightRig &rig)
{
    f.light_rigs.push_back(rig);
    return static_cast<std::uint32_t>(f.light_rigs.size() - 1);
}

std::uint32_t add_sky(render::Frame &f, world::Instance sky, std::uint64_t id)
{
    sky.id = sky.owner = id;
    f.instances.push_back(sky);
    return static_cast<std::uint32_t>(f.instances.size() - 1);
}

// The cars' parts the camera sees, in either of its two places.
void find_visible_parts(const ViewerWorld &world, const render::Frame &f, const world::Camera &previous, const world::Camera &current, const PictureRules &rules,
                        std::vector<render::VisibleInstance> &out)
{
    const core::Frustum now = core::frustum_of(world::world_to_clip(current, rules.aspect)), before = core::frustum_of(world::world_to_clip(previous, rules.aspect));
    for (std::uint32_t i = 0; i < f.instances.size(); ++i) {
        const world::Instance &part = f.instances[i];
        if (!part.flags.has(world::InstanceFlag::car)) continue;
        const world::AssetLibrary *assets = world.drivers() && world.drivers()->library == part.library ? &world.drivers()->assets : nullptr;
        for (const PlacedCar &c : world.cars())
            if (c.car->library == part.library) assets = &c.car->model.assets;
        if (!assets) continue;
        const world::Model &model = (*assets)[part.model];
        const core::Aabb box = core::transformed(model.bounds, part.current);
        if (core::overlap(now, box) == core::Overlap::outside && core::overlap(before, box) == core::Overlap::outside) continue;
        const int lod = render::choose_lod(model, current, part.current.origin, rules.lod_scale);
        if (lod >= 0) out.push_back({i, static_cast<std::uint32_t>(lod)});
    }
}

// What stands round the car nearest to the camera, for its paint and glass.
void add_reflections(const ViewerWorld &world, render::Frame &f, std::uint32_t sky, const PictureRules &rules)
{
    const core::Vec3 eye = world.camera().current().position;
    const PlacedCar *nearest = nullptr;
    float away = 80;                                    // metres: farther off nobody sees what a car reflects
    for (const PlacedCar &c : world.cars())
        if (const float d = core::length(c.placing.current.body.origin - eye); d < away) nearest = &c, away = d;
    if (!nearest) return;

    const CarPlacing &car = nearest->placing;
    auto face_camera = [&](const core::Affine &body, ReflectionFace face) {
        world::Camera c;
        c.position = body.point({0, 0, kReflectionHeight});
        c.fov_y = core::kPi / 2;
        c.far_distance = rules.far_distance;
        c.up = body.z;
        switch (face) {
        case ReflectionFace::forward: c.forward = body.x; break;
        case ReflectionFace::right: c.forward = -body.y; break;
        case ReflectionFace::back: c.forward = -body.x; break;
        case ReflectionFace::left: c.forward = body.y; break;
        case ReflectionFace::up: c.forward = body.z, c.up = -body.x; break;             // the pictures' edges meet as a cube's do
        case ReflectionFace::down: c.forward = -body.z, c.up = body.x; break;
        }
        return c;
    };
    for (const ReflectionFace face : {ReflectionFace::forward, ReflectionFace::right, ReflectionFace::back, ReflectionFace::left, ReflectionFace::up, ReflectionFace::down}) {
        render::View v;
        v.kind = render::ViewKind::reflection_face;
        v.face = face;
        v.current = face_camera(car.current.body, face);
        v.previous = car.jumped ? v.current : face_camera(car.previous.body, face);
        v.cut = car.jumped;
        v.draws_effects = false;
        render::VisibilityRules what;
        what.aspect = 1;
        what.lod_scale = rules.lod_scale * 0.5f;
        what.leave_out = world::InstanceFlag::not_in_reflection;
        render::find_visible_scenery(world.track()->scene, v.previous, v.current, what, v.scenery);
        if (sky != world::kNone) v.instances.push_back({sky, 0});
        f.views.push_back(std::move(v));
    }
}

world::Camera widened(world::Camera c, float wider)
{
    c.fov_y = 2 * std::atan(std::tan(c.fov_y * 0.5f) * wider);
    return c;
}

} // namespace

PictureRules picture_rules(const ViewerSettings &settings, int width, int height)
{
    PictureRules r;
    r.aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1));
    r.lod_scale = settings.detail;
    r.reflections = settings.render.reflections != render::Quality::off;
    r.wider = settings.field_of_view;
    return r;
}

void make_frame(const ViewerWorld &world, const PictureRules &rules, const FallingLook &falling, render::Frame &f)
{
    clear(f);
    f.previous_seconds = f.previous_scene_seconds = world.previous_seconds();
    f.seconds = f.real_seconds = f.scene_seconds = world.seconds();
    const StagedTrack *track = world.track();
    if (!track) return;
    const world::TrackScene &scene = track->scene;
    f.scenery = track->scenery;

    render::View view;
    view.current = widened(camera_at(world.camera().current(), rules.far_distance), rules.wider);
    view.cut = world.camera().jumped();
    view.previous = view.cut ? view.current : widened(camera_at(world.camera().previous(), rules.far_distance), rules.wider);
    const Weather &weather = world.weather();
    view.fog = weather.fog;
    view.light = add_rig(f, light_at(scene, view.current.position));
    view.lines = 480;                                   // the game's whole picture

    const std::uint32_t sky = scene.sky ? add_sky(f, *scene.sky, kSkyId) : world::kNone;
    const std::uint32_t reflected_sky = scene.reflection_sky ? add_sky(f, *scene.reflection_sky, kReflectedSkyId) : sky;
    for (const PlacedCar &c : world.cars()) {
        const core::Vec3 at = c.placing.current.body.origin;
        const std::uint32_t light = add_rig(f, light_at(scene, at));
        add_car(f, c.car->model, c.car->library, c.car->shape, c.placing, light, shadow_light(scene, at));
        if (world.drivers()) add_driver(f, *world.drivers(), c.car->model, c.placing, light);
    }

    if (rules.reflections) add_reflections(world, f, reflected_sky, rules);

    render::VisibilityRules what;
    what.aspect = rules.aspect;
    what.lod_scale = rules.lod_scale;
    render::find_visible_scenery(scene, view.previous, view.current, what, view.scenery);
    if (sky != world::kNone) view.instances.push_back({sky, 0});
    find_visible_parts(world, f, view.previous, view.current, rules, view.instances);

    if (scene.sun.present && weather.sun > 0) {
        f.sun.position = scene.sun.position;
        f.sun.strength = weather.sun;
        f.sun.spot = scene.sun.spot;
        f.sun.layers = scene.sun.layers;
        f.sun.library = track->library;
    }
    f.effects.tint = weather.tint;
    Glows glows(scene, track->library, {view.previous, view.current});
    glows.add(scene.flares);
    for (const PlacedCar &c : world.cars())
        glows.add(c.car->model, c.placing.jumped ? c.placing.current.body : c.placing.previous.body, c.placing.current.body, c.placing.lamps.headlights, c.placing.lamps.brakelights);
    glows.give(f.particles);
    add_falling(f.particles, falling, view.current.position, weather.rain, weather.snow, f.seconds, f.seconds - f.previous_seconds);
    f.views.push_back(std::move(view));                 // last: the faces have pictures of their own and come first
}

} // namespace app
