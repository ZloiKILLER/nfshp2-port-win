// What one picture tells the card to do, in order. Nothing here is of one card's interface: a pass says what a picture is used for next
// and what it draws with, and render/vulkan or render/d3d11 work out the rest (the waits between passes, the states, the bindings).
#pragma once
#include <cstdint>
#include <span>
#include <type_traits>

#include "render/card/memory.h"
#include "render/card/texture_table.h"
#include "render/pipes.h"

namespace render {

enum class Use : std::uint8_t {
    color_target,
    depth_target,
    depth_read,                         // tested against and sampled, not written
    sampled,
    stored,                             // written and read by compute shaders
    copied_from,
    copied_to,
    shown,                              // handed to the window
};

// Buffers written in one stage and read in a later one.
enum class Wait : std::uint8_t {
    copy_to_any,                        // a copy, then anything
    compute_to_compute,
    compute_to_draw,                    // draw commands, vertices, shaders
    any_to_compute,                     // draws of the frame before that still read what is written now
    any_to_copy,
    compute_to_read_back,
    copy_to_read_back,
};

struct ColorTarget {
    Image *image = nullptr;
    std::uint32_t layer = 0;
    bool clear = false;                 // to black
    float alpha = 0;                    // of that black
    bool forget = false;                // what it holds is of no interest
};

struct PassInfo {
    std::span<const ColorTarget> colors;
    Image *depth = nullptr;
    bool clear_depth = false;           // far away, and the stencil 0
    bool writes_depth = true;           // false: the picture is in Use::depth_read
    bool keep_depth = true;             // after the pass
    Extent extent{};
    PixelRect area{};                   // the part of it the pass is about, no width: all. Beside it nothing is drawn, and what is there is not to be asked
};

// Things a pipe's shaders see: DrawnFrame::set makes them.
enum class SetKind : std::uint8_t {
    view,                               // what a surface's shaders see beside the textures: view.glsl
    screen,                             // four pictures for a pass over a whole picture
    lamps,                              // shadow_lamps.frag
    cull,                               // cull.glsl
    image,                              // one picture into another one
    skin,                               // skin.comp, cloth.comp
    gather,                             // gather.comp
    count,
};
struct Set {
    SetKind kind = SetKind::count;      // count: nothing
    std::uint64_t value = 0;
};

struct BufferPlace {
    const Buffer *buffer = nullptr;
    std::uint64_t at = 0;
    std::uint64_t bytes = 0;            // how much of it there is, of what the processor writes
    friend bool operator==(const BufferPlace &, const BufferPlace &) = default;
};

class Commands {
public:
    Commands() = default;
    virtual ~Commands() = default;
    Commands(const Commands &) = delete;
    Commands &operator=(const Commands &) = delete;

    // forget: what it holds may be lost.
    virtual void use(Image &image, Use next, bool forget = false) = 0;
    virtual void wait(Wait what) = 0;

    virtual void begin_pass(const PassInfo &pass) = 0;                      // sets the whole of `extent` as view, its `area` as clip
    virtual void end_pass() = 0;
    virtual void view(float x, float y, float width, float height, float near_depth = 0, float far_depth = 1) = 0;             // the viewport
    virtual void clip(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height) = 0;
    void view(Extent size) { view(0, 0, static_cast<float>(size.width), static_cast<float>(size.height)); }

    // First the pipe, then what it draws with. The texture table is there for every pipe that reads textures; where a shader sees only a
    // part of it, `window` says which.
    virtual void bind(Pipe pipe) = 0;
    virtual void bind(ComputePipe pipe) = 0;
    virtual void bind(const Set &set) = 0;
    virtual void bind(const TextureWindow &window) { static_cast<void>(window); }
    virtual void constants(std::span<const std::byte> bytes) = 0;           // of the pipe bound last, all it has
    template <class T>
        requires(std::is_trivially_copyable_v<T> && !std::is_convertible_v<const T &, std::span<const std::byte>>)       // bytes are meant as they are
    void constants(const T &values)
    {
        const std::span<const std::byte> bytes = std::as_bytes(std::span<const T, 1>(&values, 1));
        constants(bytes);
    }

    // Of the pipes that draw into a view with its depth; both are said anew after a pass begins.
    virtual void depth(bool tests, bool writes) = 0;
    virtual void stencil(bool tests, std::uint8_t value) = 0;

    // By the numbers of vertex_layout(). Where draws are merged a mesh's shader reads them itself: its vertices, and the records of the draws.
    virtual void vertices(std::span<const BufferPlace> buffers) = 0;
    void vertices(const BufferPlace &one) { vertices(std::span<const BufferPlace>(&one, 1)); }
    virtual void indices(const BufferPlace &place, bool wide) = 0;          // wide: 32 bits an index, else 16
    virtual void draw(std::uint32_t vertices, std::uint32_t instances = 1, std::uint32_t first_instance = 0) = 0;
    virtual void draw_indexed(std::uint32_t indices, std::uint32_t first_index = 0, std::int32_t first_vertex = 0, std::uint32_t first_instance = 0) = 0;
    // A row of DrawCommand the processor or the card wrote: `count` of them, or as many as the number at `counted` says, at most `count`.
    virtual void draw_commands(const BufferPlace &commands, std::uint32_t count, const BufferPlace &counted) = 0;
    virtual void dispatch(std::uint32_t x, std::uint32_t y = 1, std::uint32_t z = 1) = 0;
    virtual void dispatch_told(const BufferPlace &groups) = 0;              // three numbers a shader wrote

    // Outside a pass. Pictures are in Use::copied_from and Use::copied_to.
    virtual void copy(const Buffer &from, std::uint64_t from_at, Buffer &to, std::uint64_t to_at, std::uint64_t size) = 0;
    virtual void copy(const Buffer &from, std::uint64_t from_at, Image &to) = 0;                 // its first level, row by row without a gap
    virtual void copy(Image &from, Buffer &to) = 0;                         // the same; of a depth picture the depth, 4 bytes a pixel
    virtual void copy(Image &from, Image &to) = 0;                          // of one size and format
    virtual void fill(Buffer &buffer, std::uint64_t at, std::uint64_t size, std::uint32_t value) = 0;
    // Every level of a picture out of the one before it, each pixel the middle of four; only the part `used` of the first level counts.
    // It is a colour target before and can be sampled after.
    virtual void smaller_levels(Image &image, Extent used) = 0;
};

} // namespace render
