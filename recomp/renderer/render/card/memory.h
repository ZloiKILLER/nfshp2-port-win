// Pictures and buffers on the graphics card, and the memory they live in, whatever the card is talked to with: render/vulkan and
// render/d3d11 each make these their own way. Whoever may still be drawing with one keeps a shared_ptr to it (DrawnFrame::keep).
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "core/result.h"

namespace render {

struct Extent {
    std::uint32_t width = 0, height = 0;
    friend bool operator==(const Extent &, const Extent &) = default;
};

struct PixelRect {
    std::int32_t x = 0, y = 0;
    Extent size;
};

enum class Format : std::uint8_t {
    none,
    rgba8, bgra8, rg8, r8,              // 0 to 1
    rgba10, bgra10,                     // 10 bits a colour, 2 of alpha
    rgba16f, rg16f, r32f, rgb11f,
    depth,                              // 32 bits of depth and 8 of stencil; read by a shader: the depth alone
};
std::uint32_t pixel_bytes(Format format);

enum class MemoryKind : std::uint8_t {
    card,                               // the card's own
    written,                            // written by the processor, read by the card: the card's own if it can be mapped
    staging,                            // written by the processor, copied from once
    read_back,                          // written by the card, read by the processor
};

struct BufferUse {                      // any of these together
    static constexpr std::uint32_t vertices = 1, indices = 2, storage = 4, uniform = 8, draw_commands = 16, copied_from = 32, copied_to = 64;
};

struct ImageUse {
    static constexpr std::uint32_t drawn_into = 1, sampled = 2, stored = 4, copied_from = 8, copied_to = 16;
    static constexpr std::uint32_t shown = 32;          // one of the many that surfaces show, out of the texture table
};

class Buffer {
public:
    explicit Buffer(std::uint64_t size) : size_(size) {}
    virtual ~Buffer() = default;
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;

    std::uint64_t size() const { return size_; }
    std::span<std::byte> mapped() const { return mapped_; }                 // empty: the processor does not see it
    virtual void write_anew() {}        // of a written one: nothing in it is of interest any more

protected:
    std::span<std::byte> mapped_;

private:
    std::uint64_t size_;
};

struct ImageInfo {
    Format format = Format::rgba8;
    std::uint32_t width = 1, height = 1;
    std::uint32_t levels = 1, layers = 1;
    bool cube = false;
    std::uint32_t use = ImageUse::sampled;
    bool operator==(const ImageInfo &) const = default;
};

class Image {
public:
    explicit Image(const ImageInfo &info) : info_(info) {}
    virtual ~Image() = default;
    Image(const Image &) = delete;
    Image &operator=(const Image &) = delete;

    const ImageInfo &info() const { return info_; }
    Extent extent() const { return {info_.width, info_.height}; }

protected:
    ImageInfo info_;
};

// Any thread.
class Memory {
public:
    Memory() = default;
    virtual ~Memory() = default;
    Memory(const Memory &) = delete;
    Memory &operator=(const Memory &) = delete;

    virtual core::Result<std::shared_ptr<Buffer>> buffer(std::uint64_t size, std::uint32_t use, MemoryKind kind) = 0;
    virtual core::Result<std::shared_ptr<Image>> image(const ImageInfo &info) = 0;
    // Pictures of these kinds are asked for next: a card that keeps pictures of one size together makes the room for them at once.
    virtual void expect(std::span<const ImageInfo> pictures) { static_cast<void>(pictures); }

    virtual std::uint64_t used() const = 0;             // bytes, of buffers and pictures alive
    virtual std::uint32_t largest_picture() const = 0;  // pixels each way
};

} // namespace render
