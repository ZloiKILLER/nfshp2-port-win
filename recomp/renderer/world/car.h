// A car as the import gives it.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/geometry.h"
#include "core/math.h"
#include "core/name.h"
#include "world/assets.h"
#include "world/instance.h"

namespace world {

enum class CarPartKind : std::uint8_t {
    body,
    wheel,
    wheel_blur,                         // over the wheel, the more of it the faster it turns
    brake,                              // turns with the steering, not with the wheel
    wiper,
    side_mirror,
    licence_plate,
    scuffs,                             // the marks of a damaged car, laid on the body's own triangles
    dashboard,                          // seen from inside only, as all below
    dashboard_glass,
    steering_wheel,
    speedometer_needle,
    tachometer_needle,
};

struct CarPart {
    CarPartKind kind = CarPartKind::body;
    int place = 0;                      // wheels and brakes: 0 front left, 1 front right, 2 rear right, 3 rear left. Mirrors: 0 left, 1 right.
                                        // Plates and wipers: 0, 1 as the data has them
    ModelId model;                      // with its LODs
    core::Affine rest;                  // in the car's space: x forward, y left, z up
    int damage = -1;                    // CarModel::damage; -1: does not dent
};

struct Wheel {                          // by `place` above
    core::Vec3 position;                // of its middle, in the car's space
    float radius = 0;
    float width = 0;
    float drawn_offset = 0;             // how much farther out it is drawn than it stands, metres
};

struct CarSkin {
    int number = 0;                     // the data's
    InstanceLook look;                  // the skin's textures, by slot, all lamps off. The library in the references is empty: the car's
    std::string paint;                  // the light material's name
};

// Lamps are pictures: which texture a slot shows with the lamp as it is.
enum class LampState : std::uint8_t { off, on, broken };
struct CarLampTextures {
    TextureSlot slot = TextureSlot::none;
    std::array<TextureId, 3> textures;  // by LampState
};

enum class CarLightKind : std::uint8_t { headlight, brakelight, reverselight, cop_red, cop_blue, cop_white, other };
struct CarLight {                       // where a glow is drawn
    CarLightKind kind = CarLightKind::other;
    std::string name;
    core::NameHash hash;
    int type = 0, flags = 0;            // as LightFlare's
    core::Vec3 position;
    core::Vec3 direction;
};

struct CarEmitterPlace {                // where the game's effects come from: exhausts, tyre smoke, a broken lamp
    int effect = 0;                     // the game's number for it
    core::Vec3 position;
};

// How a body dents, kept as the data has it: the body is cut into sectors seen from above; each key moves one vertex when its sector is
// hit. The keys' meaning is the game code's; `vertex` counts the vertices of the mesh (Mesh::keeps_file_order).
struct DamageKey {
    std::uint32_t vertex = 0;
    std::uint32_t packed = 0;
};
struct DamageModel {
    std::string name;
    core::NameHash hash;
    core::Vec2 low, high, center;       // the body from above
    int vertex_count = 0;               // of the mesh it was made for
    std::vector<DamageKey> keys;
};

enum class CarUse : std::uint8_t { racing, cop, traffic };

struct CarFacts {                       // of the game's table of cars, what drawing and placing a car needs
    std::string full_name, maker;
    CarUse use = CarUse::racing;
    bool open_top = false;
    core::Vec3 center_of_gravity;
    core::Vec3 headlight_position;
    float headlight_fov = 0;            // radians
    core::Vec3 driver_offset;
    core::Vec3 steering_wheel_offset;
    int default_skin = 0;
};

struct CarModel {
    std::string name;                   // the one it was asked for by: MCLAREN, or a faster MCLARENHP
    AssetLibrary assets;
    std::vector<CarPart> parts;
    std::array<Wheel, 4> wheels;
    std::vector<CarSkin> skins;
    std::vector<CarLampTextures> lamps;
    std::vector<CarLight> lights;
    std::vector<CarEmitterPlace> emitters;
    std::vector<DamageModel> damage;
    core::Aabb bounds;                  // of the body
    TextureId shadow_texture;           // the soft shadow under it
    CarFacts facts;
};

} // namespace world
