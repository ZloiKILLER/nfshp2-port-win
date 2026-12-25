#include "import/common/light_materials.h"

#include "import/common/chunks.h"

namespace disc {
namespace {

constexpr std::uint32_t kLightMaterials = 0x3401e;
constexpr std::size_t kHeaderBytes = 16, kRecordBytes = 320, kNumbersBytes = 80;

world::SurfaceLight read_numbers(Record &r, std::size_t at)
{
    auto f = [&](std::size_t i) { return r.f32(at + i * 4); };
    world::SurfaceLight l;
    l.shine_power = f(0) * f(2);
    l.shine_strength = f(1) * f(3);
    l.diffuse = {f(4), f(5), f(6)};
    l.reflection_low = f(7);
    l.specular = {f(8), f(9), f(10)};
    l.reflection_high = f(11);
    l.gloss_power = f(12) * f(14);
    l.gloss_strength = f(13) * f(15);
    l.gloss_low = f(16) / 128;          // the console's alpha: 128 is all of it
    l.gloss_high = f(17) / 128;
    l.vertex_colour_mix = f(18);
    return l;
}

} // namespace

core::Result<std::vector<LightMaterial>> read_light_materials(std::span<const std::byte> file)
{
    std::vector<LightMaterial> list;
    bool good = true;
    each_chunk(file, [&](const Chunk &chunk) {
        if (chunk.id != kLightMaterials) return;
        const auto bytes = chunk.aligned(16);
        Record r(bytes);
        const std::uint32_t count = r.u32(8) == 1 ? r.u32(12) : 0;
        for (std::size_t i = 0; i < count && r.good(); ++i) {
            const std::size_t at = kHeaderBytes + i * kRecordBytes;
            LightMaterial m;
            m.hash = r.hash(at + 8);
            m.name = r.text(at + 12, 20);
            m.menu = read_numbers(r, at + 32);
            m.menu.reflects_evenly = true;
            m.race = read_numbers(r, at + 32 + kNumbersBytes);
            list.push_back(std::move(m));
        }
        good = good && r.good();
    });
    if (!good || list.empty()) return core::Error{"no light materials in the file"};
    return list;
}

} // namespace disc
