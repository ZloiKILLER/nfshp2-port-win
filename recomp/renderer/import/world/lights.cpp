#include "import/world/lights.h"

namespace disc {
namespace {

constexpr std::uint32_t kLights = 0x34018, kFlares = 0x3401b;
constexpr std::size_t kLightBytes = 96, kFlareBytes = 80;
constexpr int kAmbient = 0, kLamp = 2;                  // the kinds of light the game's own search takes
constexpr int kMixedIn = 2;                             // the fading of an ambient light that is mixed in by its influence

} // namespace

core::Result<std::vector<world::TrackLight>> read_lights(const ChunkIndex &file, TrackReport &report)
{
    std::vector<world::TrackLight> lights;
    for (const Chunk &chunk : file.all(kLights)) {
        Record r(chunk.aligned(16));
        for (std::size_t at = 0; at + kLightBytes <= r.size(); at += kLightBytes) {
            world::TrackLight light;
            light.name = r.text(at, 32);
            const int kind = r.u8(at + 36), fading = r.u8(at + 37);
            if (kind != kAmbient && kind != kLamp) {
                ++report.unknown_lights;
                continue;
            }
            light.kind = kind == kAmbient ? world::TrackLightKind::ambient : world::TrackLightKind::lamp;
            light.ambient_adds = kind == kAmbient && fading == kMixedIn;
            auto part = [&](std::size_t c) { return static_cast<float>(r.u8(at + 44 + c)) / 128.0f; };
            light.colour = {part(0), part(1), part(2)};
            light.position = r.vec3(at + 48);
            light.reach = r.f32(at + 60);
            light.direction = r.vec3(at + 64);
            light.intensity = r.f32(at + 76);
            light.fade_start = r.f32(at + 80);
            lights.push_back(std::move(light));
        }
    }
    return lights;
}

core::Result<std::vector<world::LightFlare>> read_flares(const ChunkIndex &file)
{
    std::vector<world::LightFlare> flares;
    for (const Chunk &chunk : file.all(kFlares)) {
        Record r(chunk.aligned(16));
        for (std::size_t at = 0; at + kFlareBytes <= r.size(); at += kFlareBytes) {
            world::LightFlare flare;
            flare.hash = r.hash(at + 8);
            flare.enabled = r.s8(at + 12) != 0;
            flare.type = r.s8(at + 13);
            flare.flags = r.s16(at + 14);
            flare.name = r.text(at + 16, 32);
            flare.position = r.vec3(at + 48);
            flare.direction = r.vec3(at + 64);
            flares.push_back(std::move(flare));
        }
    }
    return flares;
}

} // namespace disc
