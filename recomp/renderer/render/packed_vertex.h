// A vertex as the card holds it: 32 bytes.
#pragma once
#include <cstdint>
#include <span>

#include "render/records.h"
#include "world/mesh.h"

namespace render {

inline constexpr std::uint32_t kVerticesOfAMesh = 1u << 18;                // the bits an index has for them where it tells the draw too: mesh_words.glsl

struct PackedVertex {
    Vec3 position;
    std::uint32_t normal = 0;           // 10 bits each, 0..1023 for -1..1; the top two bits: there is one
    std::uint16_t color[3] = {};        // half floats: up to 2, and smooth where it is dark
    std::uint16_t alpha_levels = 0;     // 7 bits of alpha, 8 of LevelRule::repeats (level_word), the top one: twice as steep
    Vec2 uv;
};
static_assert(sizeof(PackedVertex) == 32);

std::uint16_t half_of(float v);         // to the nearest; what is too large becomes the largest
float from_half(std::uint16_t h);
std::uint16_t level_word(const world::LevelRule &r);                       // the nine bits of it: shaders/own_level.glsl
PackedVertex pack(const world::Vertex &v);
void pack(std::span<const world::Vertex> from, std::span<PackedVertex> to);
std::uint32_t pack(const world::BoneWeight &w);

} // namespace render
