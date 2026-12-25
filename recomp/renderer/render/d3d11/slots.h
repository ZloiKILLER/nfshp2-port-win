// Where things are bound: Direct3D 11 has flat rows of slots where the shaders speak of sets. tools/direct3d_shaders.py lays them out.
#pragma once
#include <cstdint>

namespace render::d3d11 {

struct ShaderSlots {                    // what a shader's text names, a bit a slot
    std::uint64_t reads = 0;            // t
    std::uint32_t samplers = 0, constants = 0, writes = 0;                  // s, b, u
};

inline constexpr std::uint32_t kFirstOfSet = 16, kReads = 48;               // binding b of the set a pipe sees: t(16 + b)
inline constexpr std::uint32_t kSetSamplers = 12, kSamplers = 16;           // its samplers: s(12 + b % 4)
inline constexpr std::uint32_t kMeshVertices = 40, kMeshRecords = 41;       // t, of the vertex shader of a mesh
inline constexpr std::uint32_t kPushed = 0, kUniform = 1, kFirstInstance = 2;                 // b
inline constexpr std::uint32_t kWrites = 8;

} // namespace render::d3d11
