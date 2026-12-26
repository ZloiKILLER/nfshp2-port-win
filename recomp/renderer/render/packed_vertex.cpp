#include "render/packed_vertex.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace render {

std::uint16_t half_of(float v)
{
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(v), sign = bits >> 16 & 0x8000u;
    const float a = std::bit_cast<float>(bits & 0x7fffffffu);
    if (!(a >= 5.9604645e-8f * 0.5f)) return static_cast<std::uint16_t>(sign);          // nothing, or not a number
    if (a >= 65504.0f) return static_cast<std::uint16_t>(sign | 0x7bffu);
    if (a < 6.1035156e-5f) return static_cast<std::uint16_t>(sign | static_cast<std::uint32_t>(a * 16777216.0f + 0.5f));
    const std::uint32_t rounded = std::bit_cast<std::uint32_t>(a) + 0x1000u;            // a carry goes on into the exponent, as it should
    return static_cast<std::uint16_t>(sign | ((rounded >> 13) - (112u << 10)));
}

float from_half(std::uint16_t h)
{
    const std::uint32_t sign = (h & 0x8000u) << 16, exponent = h >> 10 & 31u, part = h & 0x3ffu;
    const float a = exponent == 0 ? static_cast<float>(part) * 5.9604645e-8f : std::bit_cast<float>((exponent + 112u) << 23 | part << 13);
    return std::bit_cast<float>(std::bit_cast<std::uint32_t>(a) | sign);
}

namespace {
std::uint32_t ten_bits(float v) { return static_cast<std::uint32_t>(std::clamp(v * 0.5f + 0.5f, 0.0f, 1.0f) * 1023.0f + 0.5f); }
}

std::uint16_t level_word(const world::LevelRule &r)
{
    if (r.repeats == world::LevelRule::kByCard) return 0;
    if (r.repeats == world::LevelRule::kUnsaid) return 1;
    if (r.repeats >= world::LevelRule::kSmallest) return 255;
    // sixteenths from -9.75: fewer repeats than one in 860 metres are no picture's
    const int sixteenths = static_cast<int>(std::floor((r.repeats + 9.75f) * 16 + 0.5f));
    return static_cast<std::uint16_t>((2 + std::clamp(sixteenths, 0, 252)) | (r.steepness > 1 ? 256 : 0));
}

PackedVertex pack(const world::Vertex &v)
{
    PackedVertex p;
    p.position = v.position;
    if (core::dot(v.normal, v.normal) > 0.0f) p.normal = ten_bits(v.normal.x) | ten_bits(v.normal.y) << 10 | ten_bits(v.normal.z) << 20 | 3u << 30;
    p.color[0] = half_of(v.colour.x);
    p.color[1] = half_of(v.colour.y);
    p.color[2] = half_of(v.colour.z);
    p.alpha_levels = static_cast<std::uint16_t>(static_cast<int>(std::clamp(v.colour.w, 0.0f, 1.0f) * 127 + 0.5f) | level_word(v.levels) << 7);
    p.uv = v.uv;
    return p;
}

void pack(std::span<const world::Vertex> from, std::span<PackedVertex> to)
{
    for (std::size_t i = 0; i < from.size(); ++i) to[i] = pack(from[i]);
}

std::uint32_t pack(const world::BoneWeight &w)
{
    return w.bone_a | static_cast<std::uint32_t>(w.bone_b) << 8 | static_cast<std::uint32_t>(std::clamp(w.weight_a, 0.0f, 1.0f) * 65535.0f + 0.5f) << 16;
}

} // namespace render
