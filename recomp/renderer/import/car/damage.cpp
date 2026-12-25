#include "import/car/damage.h"

#include <format>

#include "import/common/chunks.h"

namespace disc {
namespace {

constexpr std::uint32_t kDamage = 0x34030;
constexpr std::size_t kHeaderBytes = 84;
constexpr float kDentStep = 0.02f;                      // metres
constexpr float kShadeStep = 8.0f / 255.0f;             // of world::Vertex::colour on a lit surface

int six_bits(std::uint32_t packed, int from)
{
    const int v = static_cast<int>(packed >> from & 63);
    return v < 32 ? v : v - 64;
}

} // namespace

core::Vec3 full_dent(std::uint32_t packed)
{
    auto axis = [&](int from) { return static_cast<float>(six_bits(packed, from)) * kDentStep; };
    return {axis(14), axis(20), axis(26)};
}

float full_shade(std::uint32_t packed) { return static_cast<float>(-six_bits(packed, 8)) * kShadeStep; }

core::Result<std::vector<world::DamageModel>> read_damage(std::span<const std::byte> geometry)
{
    std::vector<world::DamageModel> models;
    std::string error;
    each_chunk(geometry, [&](const Chunk &chunk) {
        if (chunk.id != kDamage) return;
        Record r(chunk.body);
        world::DamageModel m;
        m.name = r.text(8, 32);
        m.hash = r.hash(40);
        m.low = {r.f32(44), r.f32(48)};
        m.high = {r.f32(52), r.f32(56)};
        m.center = {r.f32(60), r.f32(64)};
        m.vertex_count = r.s32(68);
        const std::size_t packed = r.u32(72);
        for (std::size_t k = 0; k < packed && r.good(); ++k) {
            const std::uint32_t key = r.u32(kHeaderBytes + k * 4);
            for (std::uint32_t n = 0; n <= (key & 7); ++n) m.keys.push_back({static_cast<std::uint32_t>(m.keys.size()), key & ~7u});
        }
        if (!r.good() || m.keys.size() != static_cast<std::size_t>(m.vertex_count))
            error = std::format("damage of {}: {} keys for {} vertices", m.name, m.keys.size(), m.vertex_count);
        models.push_back(std::move(m));
    });
    if (!error.empty()) return core::Error{error};
    return models;
}

} // namespace disc
