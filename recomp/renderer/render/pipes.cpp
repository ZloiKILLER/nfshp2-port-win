#include "render/pipes.h"

#include <cstddef>

#include "render/packed_vertex.h"
#include "render/records.h"

namespace render {
namespace {

constexpr Recipe kRecipes[] = {
#define PIPE(id, name, vertex, fragment, vertices, mix, target, depth, stencil, choice0, choice1, shape, hides, sees)                                             \
    {name, Vertices::vertices, Mix::mix, Target::target, DepthRule::depth, StencilRule::stencil, {(choice0) != 0, (choice1) != 0}, Shape::shape, Hides::hides, Sees::sees},
#define COMPUTE_PIPE(...)
#include "render/pipes.inc"
#undef PIPE
#undef COMPUTE_PIPE
};
static_assert(std::size(kRecipes) == static_cast<std::size_t>(Pipe::count));

constexpr const char *kComputeNames[] = {
#define PIPE(...)
#define COMPUTE_PIPE(id, name, shader, sees) name,
#include "render/pipes.inc"
#undef PIPE
#undef COMPUTE_PIPE
};
static_assert(std::size(kComputeNames) == static_cast<std::size_t>(ComputePipe::count));

} // namespace

const Recipe &recipe(Pipe pipe) { return kRecipes[static_cast<std::size_t>(pipe)]; }
const char *name_of(ComputePipe pipe) { return kComputeNames[static_cast<std::size_t>(pipe)]; }

Format format_of(Target target, const PictureFormats &formats)
{
    switch (target) {
    case Target::scene:
    case Target::scene_alone: return formats.scene;
    case Target::window: return formats.window;
    case Target::screen: return formats.screen;
    case Target::glow: return formats.glow;
    case Target::smoke: return formats.smoke;
    case Target::shade: return formats.shade;
    case Target::distance: return Format::r32f;         // a depth as it is, to the bit
    case Target::edges: return Format::rg8;
    case Target::weights: return Format::rgba8;
    }
    return Format::none;
}

VertexLayout vertex_layout(Vertices v)
{
    using enum VertexValue::Kind;
    VertexLayout l;
    auto buffer = [&](std::size_t size, bool once_a_draw) { l.buffers[l.buffer_count++] = {static_cast<std::uint32_t>(size), once_a_draw}; };
    auto value = [&](std::uint32_t location, VertexValue::Kind kind, std::size_t at) { l.values[l.value_count++] = {kind, location, l.buffer_count - 1, static_cast<std::uint32_t>(at)}; };
    switch (v) {
    case Vertices::none: break;
    case Vertices::mesh:
    case Vertices::mesh_lit:
        buffer(sizeof(PackedVertex), false);
        value(0, f3, offsetof(PackedVertex, position));
        if (v == Vertices::mesh_lit) value(1, unsigned_10_10_10_2, offsetof(PackedVertex, normal));
        value(2, short4, offsetof(PackedVertex, color));
        value(3, f2, offsetof(PackedVertex, uv));
        buffer(sizeof(DrawRecord), true);
        value(4, f4, offsetof(DrawRecord, row0));
        value(5, f4, offsetof(DrawRecord, row1));
        value(6, f4, offsetof(DrawRecord, row2));
        value(7, f4, offsetof(DrawRecord, tint));
        value(8, f4, offsetof(DrawRecord, more));
        value(9, u4, offsetof(DrawRecord, textures));
        break;
    case Vertices::mesh_place:
    case Vertices::thing:
        buffer(sizeof(PackedVertex), false);
        value(0, f3, offsetof(PackedVertex, position));
        break;
    case Vertices::mesh_holes:
        buffer(sizeof(PackedVertex), false);
        value(0, f3, offsetof(PackedVertex, position));
        value(2, short4, offsetof(PackedVertex, color));
        value(3, f2, offsetof(PackedVertex, uv));
        break;
    case Vertices::particle:
        buffer(sizeof(ParticleRecord), true);
        value(0, f3, offsetof(ParticleRecord, before));
        value(1, f3, offsetof(ParticleRecord, now));
        value(2, f4, offsetof(ParticleRecord, size));
        value(3, f2, offsetof(ParticleRecord, angle));
        value(4, f4, offsetof(ParticleRecord, color_before));
        value(5, f4, offsetof(ParticleRecord, color_now));
        value(6, f4, offsetof(ParticleRecord, uv));
        value(7, f3, offsetof(ParticleRecord, along));
        value(8, f4, offsetof(ParticleRecord, kind));
        value(9, u1, offsetof(ParticleRecord, texture));
        value(10, f4, offsetof(ParticleRecord, uv_before));
        break;
    case Vertices::ribbon:
        buffer(sizeof(RibbonVertex), false);
        value(0, f3, offsetof(RibbonVertex, before));
        value(1, f3, offsetof(RibbonVertex, now));
        value(2, f4, offsetof(RibbonVertex, color));
        value(3, f2, offsetof(RibbonVertex, uv));
        buffer(sizeof(RibbonRecord), true);
        value(4, f4, offsetof(RibbonRecord, kind));
        value(5, u1, offsetof(RibbonRecord, texture));
        break;
    case Vertices::sun:
        buffer(sizeof(SunRecord), true);
        value(0, f4, offsetof(SunRecord, place));
        value(1, f4, offsetof(SunRecord, offset));
        value(2, f4, offsetof(SunRecord, color));
        value(3, u2, offsetof(SunRecord, texture));
        value(4, f4, offsetof(SunRecord, size));
        break;
    case Vertices::shadow_box:
        buffer(sizeof(Vec4), false);
        value(0, f4, 0);
        buffer(sizeof(ShadowRecord), true);
        for (std::uint32_t i = 0; i < 7; ++i) value(1 + i, f4, i * sizeof(Vec4));
        break;
    case Vertices::corners:
        buffer(sizeof(Vec4), false);
        value(0, f4, 0);
        break;
    case Vertices::ground_shade:
        buffer(sizeof(Vec4), false);
        value(0, f4, 0);
        buffer(sizeof(GroundShadeRecord), true);
        for (std::uint32_t i = 0; i < 5; ++i) value(1 + i, f4, i * sizeof(Vec4));
        value(6, u1, offsetof(GroundShadeRecord, texture));
        break;
    case Vertices::quad:
        buffer(sizeof(QuadVertex), false);
        value(0, f2, offsetof(QuadVertex, position));
        value(1, f3, offsetof(QuadVertex, uv));
        value(2, f4, offsetof(QuadVertex, color));
        value(3, u2, offsetof(QuadVertex, texture));
        value(4, f4, offsetof(QuadVertex, cell));
        value(5, f2, offsetof(QuadVertex, mask_uv));
        value(6, u1, offsetof(QuadVertex, mask));
        break;
    }
    return l;
}

} // namespace render
