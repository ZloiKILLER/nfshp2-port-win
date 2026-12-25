#include "import/world/weather.h"

#include <algorithm>
#include <format>
#include <map>

#include "import/world/fog_curve.h"

namespace disc {
namespace {

constexpr std::uint32_t kWeather = 0x34250;
constexpr int kVersion = 2;                             // the game passes over any other
constexpr std::size_t kHeaderBytes = 16, kRegionBytes = 128;
constexpr int kKinds = 4;                               // in the order of world::WeatherKind

} // namespace

core::Result<std::vector<world::WeatherRegion>> read_weather(const ChunkIndex &file, TrackReport &report)
{
    std::vector<world::WeatherRegion> regions;
    std::map<float, FogCurve> curves;                   // by where the fog begins: a track has two or three
    for (const Chunk &chunk : file.all(kWeather)) {
        Record r(chunk.aligned(16));
        if (r.s32(8) != kVersion) continue;
        const int count = r.s32(12);
        for (int i = 0; i < count && r.good(); ++i) {
            const std::size_t at = kHeaderBytes + static_cast<std::size_t>(i) * kRegionBytes;
            const int kind = r.s32(at + 80);
            if (kind < 0 || kind >= kKinds) {
                ++report.other_weather;
                continue;
            }
            world::WeatherRegion region;
            region.hash = r.hash(at + 8);
            region.group_hash = r.hash(at + 12);
            region.name = r.text(at + 16, 32);
            region.group = r.text(at + 48, 32);
            region.kind = static_cast<world::WeatherKind>(kind);
            region.position = r.vec3(at + 96);
            region.radius = r.f32(at + 108);
            region.intensity = r.f32(at + 112);
            region.falloff_start = r.f32(at + 116);
            if (region.kind == world::WeatherKind::fog) {
                const float first = r.f32(at + 88);
                const auto [curve, fresh] = curves.try_emplace(first);
                if (fresh) curve->second = fog_curve(first);
                auto part = [&](std::size_t c) { return static_cast<float>(r.u8(at + 84 + c)) / 255.0f; };
                region.fog = {{part(0), part(1), part(2)}, 1, curve->second.start, curve->second.full, curve->second.power};
                report.fog_error = std::max(report.fog_error, curve->second.error);
            }
            regions.push_back(std::move(region));
        }
        if (!r.good()) return core::Error{"the weather is cut short"};
    }
    return regions;
}

} // namespace disc
