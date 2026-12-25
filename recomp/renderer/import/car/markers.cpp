#include "import/car/markers.h"

#include <algorithm>
#include <string_view>

#include "import/car/car_tables.h"
#include "import/common/chunks.h"

namespace disc {
namespace {

using world::CarLightKind;

constexpr std::uint32_t kMarkers = 0x34013;
constexpr std::size_t kMarkerBytes = 32;

struct LightName {
    std::string_view name;
    CarLightKind kind;
    int type, flags;
};
constexpr LightName kLights[] = {
    {"FLARE_HEADLIGHT_LEFT", CarLightKind::headlight, 0, 0},
    {"FLARE_HEADLIGHT_RIGHT", CarLightKind::headlight, 0, 0},
    {"FLARE_BRAKELIGHT_LEFT", CarLightKind::brakelight, 1, 0},
    {"FLARE_BRAKELIGHT_RIGHT", CarLightKind::brakelight, 1, 0},
    {"FLARE_BRAKELIGHT_MIDDLE", CarLightKind::brakelight, 1, 0},
    {"FLARE_REVERSELIGHT_LEFT", CarLightKind::reverselight, 2, 0},
    {"FLARE_REVERSELIGHT_RIGHT", CarLightKind::reverselight, 2, 0},
    {"COPLIGHTRED", CarLightKind::cop_red, 4, 1},
    {"COPLIGHTBLUE", CarLightKind::cop_blue, 5, 1},
    {"COPLIGHTWHITE", CarLightKind::cop_white, 6, 0},
    {"HEADLIGHT_RIGHT", CarLightKind::other, 7, 0},     // the beam before it, not a glow
    {"HEADLIGHT_LEFT", CarLightKind::other, 8, 0},
};

struct EmitterName {
    std::string_view name;
    int effect, effect_too;             // -1: only one
};
constexpr EmitterName kEmitters[] = {
    {"ENGINE", 9, -1},
    {"EXHAUST", 10, -1},
    {"EXHAUST_LEFT", 10, -1},
    {"EXHAUST_RIGHT", 10, -1},
    {"RADIATOR", 11, -1},
    {"WINDOW_FRONT", 12, -1},
    {"WINDOW_REAR", 13, -1},
    {"WINDOW_LEFT_FRONT", 14, -1},
    {"WINDOW_LEFT_REAR", 15, -1},
    {"WINDOW_RIGHT_FRONT", 16, -1},
    {"WINDOW_RIGHT_REAR", 17, -1},
    {"HEADLIGHT_LEFT", 18, 20},
    {"HEADLIGHT_RIGHT", 18, 21},
    {"BRAKELIGHT_LEFT", 19, 22},
    {"BRAKELIGHT_RIGHT", 19, 23},
    {"SIDE_MIRROR_LEFT", 24, -1},
    {"SIDE_MIRROR_RIGHT", 25, -1},
    {"LICENSE_PLATE_FRONT", 26, -1},
    {"LICENSE_PLATE_REAR", 27, -1},
};

template <class T, std::size_t N>
const T *by_name(const T (&list)[N], core::NameHash name)
{
    const auto at = std::find_if(std::begin(list), std::end(list), [&](const T &t) { return core::name_hash(t.name) == name; });
    return at == std::end(list) ? nullptr : at;
}

// The car's middle, then under its wheels by pairs, then each wheel.
void add_wheel_places(const CarRecord &car, std::vector<world::CarEmitterPlace> &emitters)
{
    const auto &w = car.wheels;
    auto middle = [&](std::size_t a, std::size_t b) { return (w[a].position + w[b].position) * 0.5f; };
    emitters.push_back({0, {}});
    emitters.push_back({1, middle(0, 1)});
    emitters.push_back({2, middle(2, 3)});
    emitters.push_back({3, middle(0, 3)});
    emitters.push_back({4, middle(1, 2)});
    for (std::size_t i = 0; i < w.size(); ++i) emitters.push_back({5 + static_cast<int>(i), w[i].position});
}

} // namespace

CarMarkers read_markers(std::span<const std::byte> geometry, const CarRecord &car, core::Vec3 body_origin)
{
    CarMarkers markers;
    add_wheel_places(car, markers.emitters);
    const core::NameHash models = core::name_hash(car.models);
    each_chunk(geometry, [&](const Chunk &chunk) {
        if (chunk.id != kMarkers) return;
        const auto bytes = chunk.aligned(16);
        for (std::size_t at = 0; at + kMarkerBytes <= bytes.size(); at += kMarkerBytes) {
            Record r(bytes.subspan(at, kMarkerBytes));
            if (r.hash(12) != models) continue;
            const core::NameHash name = r.hash(8);
            const core::Vec3 position = r.vec3(16) - body_origin;
            const LightName *light = by_name(kLights, name);
            const EmitterName *emitter = by_name(kEmitters, name);
            if (light) {
                const std::size_t direction = r.u32(28) >> 8 & 0xff;
                markers.lights.push_back({light->kind, std::string(light->name), name, light->type, light->flags, position,
                                          direction < light_directions().size() ? light_directions()[direction] : core::Vec3{}});
            }
            if (emitter)
                for (int effect : {emitter->effect, emitter->effect_too})
                    if (effect >= 0) markers.emitters.push_back({effect, position});
            if (!light && !emitter) ++markers.unknown;
        }
    });
    return markers;
}

} // namespace disc
