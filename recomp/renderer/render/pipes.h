// The pipes by name (pipes.inc has them all), and what each is made of but for its shaders' code, which every card has in its own language.
#pragma once
#include <array>
#include <cstdint>
#include <span>

#include "render/card/memory.h"

namespace render {

enum class Pipe : std::uint8_t {
#define PIPE(id, ...) id,
#define COMPUTE_PIPE(...)
#include "render/pipes.inc"
#undef PIPE
#undef COMPUTE_PIPE
    count
};
enum class ComputePipe : std::uint8_t {
#define PIPE(...)
#define COMPUTE_PIPE(id, ...) id,
#include "render/pipes.inc"
#undef PIPE
#undef COMPUTE_PIPE
    count
};

// thing: a mesh by itself, its places alone: the ones before are merged where the card merges draws (CardTraits::merges_draws)
enum class Vertices : std::uint8_t { none, mesh, mesh_lit, mesh_place, mesh_holes, thing, particle, ribbon, sun, shadow_box, corners, ground_shade, quad };
// over: what comes times 1, what is there times the rest of its alpha. take: what comes off what is there; turn: what is there, times its
// alpha, off what comes
enum class Mix : std::uint8_t { replace, over, air, largest, take, turn };
enum class Target : std::uint8_t { scene, scene_alone, window, screen, glow, smoke, shade, distance, edges, weights };      // scene has the depth with it
enum class DepthRule : std::uint8_t { none, nearer, at_least, behind };     // the nearest is 1, the farthest 0
enum class StencilRule : std::uint8_t { none, write, world_only, others_only };       // world_only, others_only: the reference is 0
enum class Shape : std::uint8_t { triangles, strip };
enum class Hides : std::uint8_t { nothing, front };
// view: textures, SetKind::view. cast: textures, 80 bytes. quads: textures, 16 bytes. screen: SetKind::screen, 128 bytes. lamps: SetKind::lamps.
enum class Sees : std::uint8_t { view, cast, quads, screen, lamps };

struct Recipe {
    const char *name = "";
    Vertices vertices = Vertices::none;
    Mix mix = Mix::replace;
    Target target = Target::scene;
    DepthRule depth = DepthRule::none;
    StencilRule stencil = StencilRule::none;
    std::array<bool, 2> choices{};      // the fragment shader's constants 0 and 1
    Shape shape = Shape::triangles;
    Hides hides = Hides::nothing;
    Sees sees = Sees::view;

    bool reads_textures() const { return sees == Sees::view || sees == Sees::cast || sees == Sees::quads; }
    // Whether its depth test, depth write and stencil are said with every draw: Commands::depth, Commands::stencil. These are of all
    // surfaces, whatever they are drawn into.
    bool told_depth() const { return target == Target::scene || sees == Sees::view; }
};
const Recipe &recipe(Pipe pipe);
const char *name_of(ComputePipe pipe);
inline const char *name_of(Pipe pipe) { return recipe(pipe).name; }

struct PictureFormats {
    Format scene = Format::rgba8;
    Format depth = Format::depth;
    Format window = Format::bgra8;      // the finished picture
    Format screen = Format::bgra8;      // the window's own, another one if it shows more than white
    Format glow = Format::rgb11f;       // bloom, blurred pictures
    Format smoke = Format::rgba16f;     // large clouds of it: small_smoke.h
    Format shade = Format::rg16f;       // ambient occlusion and its distance; the shadow map
};
Format format_of(Target target, const PictureFormats &formats);

// The numbers a vertex shader gets, by its `location`, and where they lie in the buffers bound for it.
struct VertexValue {
    enum class Kind : std::uint8_t { f2, f3, f4, half4, short4, unsigned_10_10_10_2, u1, u2, u4 } kind = Kind::f4;
    std::uint32_t location = 0, buffer = 0, at = 0;
};
struct VertexLayout {
    struct From {
        std::uint32_t size = 0;
        bool once_a_draw = false;       // else once a vertex
    };
    std::array<From, 2> buffers{};
    std::uint32_t buffer_count = 0;
    std::array<VertexValue, 12> values{};
    std::uint32_t value_count = 0;
};
VertexLayout vertex_layout(Vertices vertices);

} // namespace render
