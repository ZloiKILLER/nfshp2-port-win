#include "app/car_parts.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "app/light_rules.h"

namespace app {
namespace {

// The soft shade under a car: of the body's size, over ground a little higher and lower than where the wheels stand, metres.
constexpr float kShadeSize = 0.95f, kShadeAbove = 0.25f, kShadeBelow = 0.6f;

// A disc over the rim hides its spokes the more the faster the wheel turns: as much of it as this for each radian a second, at most the
// second number.
constexpr float kBlurGrows = 0.02f * 0.703f, kMostBlur = 0.703f, kLeastBlur = 0.02f;

bool shown(world::CarPartKind kind)
{
    switch (kind) {
    case world::CarPartKind::body:
    case world::CarPartKind::brake:
    case world::CarPartKind::wiper:
    case world::CarPartKind::side_mirror:
    case world::CarPartKind::licence_plate:
    case world::CarPartKind::wheel:
    case world::CarPartKind::wheel_blur: return true;
    default: return false;                              // damage, and what is seen from inside only
    }
}

bool on_wheel(world::CarPartKind kind) { return kind == world::CarPartKind::wheel || kind == world::CarPartKind::wheel_blur || kind == world::CarPartKind::brake; }

core::Affine place_of(const world::CarPart &part, const CarPose &pose)
{
    const bool steered = on_wheel(part.kind) && part.place < 2;
    if (!steered) return pose.body * part.rest;
    core::Affine turned = part.rest;                    // about its own middle
    turned.origin = {};
    turned = core::rotation_z(pose.steer) * turned;
    turned.origin = part.rest.origin;
    return pose.body * turned;
}

// The data's wheels are laid in turned round on one side: their own turn is then the other way.
float spin_sign(const world::CarPart &part) { return core::cross(part.rest.z, part.rest.x).y < 0 ? -1.0f : 1.0f; }

} // namespace

world::InstanceLook car_look(const world::CarModel &car, world::LibraryId library, int skin, CarLamps lamps)
{
    world::InstanceLook look;
    if (!car.skins.empty()) look = car.skins[static_cast<std::size_t>(std::clamp(skin, 0, static_cast<int>(car.skins.size()) - 1))].look;
    for (world::TextureRef &t : look.textures)
        if (t.texture.valid()) t.library = library;
    for (const world::CarLampTextures &lamp : car.lamps) {
        const bool head = lamp.slot == world::TextureSlot::headlight_left || lamp.slot == world::TextureSlot::headlight_right || lamp.slot == world::TextureSlot::headlight_glass;
        const bool brake = lamp.slot == world::TextureSlot::brakelight_left || lamp.slot == world::TextureSlot::brakelight_right || lamp.slot == world::TextureSlot::brakelight_centre;
        const bool on = (head && lamps.headlights) || (brake && lamps.brakelights);
        const world::TextureId texture = lamp.textures[static_cast<std::size_t>(on ? world::LampState::on : world::LampState::off)];
        if (texture.valid()) look.textures[static_cast<std::size_t>(lamp.slot)] = {library, texture};
    }
    return look;
}

void add_car(render::Frame &frame, const world::CarModel &car, world::LibraryId library, const CarShape &shape, const CarPlacing &placing, std::uint32_t light,
             core::Vec3 shadow_from)
{
    const auto look = static_cast<std::uint32_t>(frame.looks.size());
    frame.looks.push_back(car_look(car, library, placing.skin, placing.lamps));

    core::Aabb bounds = shape.bounds;
    world::InstanceFlags flags = world::InstanceFlag::car | world::InstanceFlag::casts_shadow | world::InstanceFlag::no_ao;
    if (placing.jumped) flags.set(world::InstanceFlag::jumped);
    for (std::size_t i = 0; i < car.parts.size(); ++i) {
        const world::CarPart &part = car.parts[i];
        if (!shown(part.kind) || !part.model.valid()) continue;
        world::Instance instance;
        instance.id = placing.id + 1 + std::min<std::uint64_t>(i, kCarPartIds - 3);
        instance.owner = placing.id;
        instance.library = library;
        instance.model = part.model;
        instance.previous = place_of(part, placing.previous);
        instance.current = place_of(part, placing.current);
        instance.flags = flags;
        instance.light = light;
        instance.look = look;
        if (part.kind == world::CarPartKind::wheel_blur) {
            const float turns = std::abs(placing.current.speed) / std::max(shape.radius[static_cast<std::size_t>(std::clamp(part.place, 0, 3))], 0.1f);
            instance.tint.w = std::min(turns * kBlurGrows, kMostBlur);
            if (instance.tint.w < kLeastBlur) continue;
            instance.flags.set(world::InstanceFlag::casts_shadow, false);
        }
        if (on_wheel(part.kind)) {
            bounds.join(core::transformed(car.assets[part.model].bounds, part.rest));
            if (part.kind != world::CarPartKind::brake) {
                const auto wheel = static_cast<std::size_t>(std::clamp(part.place, 0, 3));
                const float sign = spin_sign(part);
                instance.previous_spin = placing.previous.spin[wheel] * sign;
                instance.current_spin = placing.current.spin[wheel] * sign;
            }
        }
        if (part.kind == world::CarPartKind::side_mirror)
            frame.side_mirrors.push_back({static_cast<std::uint32_t>(frame.instances.size()), car.assets[part.model].bounds});
        frame.instances.push_back(instance);
    }

    render::Shadow shadow;
    shadow.owner = placing.id;
    shadow.previous = placing.jumped ? placing.current.body : placing.previous.body;
    shadow.current = placing.current.body;
    shadow.bounds = bounds;
    shadow.light = shadow_from;
    shadow.reach = shadow_reach(bounds);
    const ShadowStrength strength = shadow_strength(frame.light_rigs[light]);
    shadow.strength = strength.cast;
    frame.shadows.push_back(shadow);

    if (!car.shadow_texture.valid()) return;
    float ground = 0;                                   // where the wheels stand, in the car's space
    for (const world::Wheel &w : car.wheels) ground += (w.position.z - w.radius) / static_cast<float>(car.wheels.size());
    render::GroundShade shade;
    shade.previous = shadow.previous;
    shade.current = shadow.current;
    shade.box.low = {car.bounds.low.x * kShadeSize, car.bounds.low.y * kShadeSize, ground - kShadeBelow};
    shade.box.high = {car.bounds.high.x * kShadeSize, car.bounds.high.y * kShadeSize, ground + kShadeAbove};
    shade.texture = {library, car.shadow_texture};
    shade.strength = strength.under;
    frame.ground_shades.push_back(shade);
}

} // namespace app
