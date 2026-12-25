// The disc's pictures, packed for the console's picture memory, to plain RGBA.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace disc {

struct PackedPicture {
    int width = 0;
    int height = 0;
    int bits = 0;                       // a pixel: 4 or 8 (numbers of a palette), 32
    int buffer_width = 0;               // of picture memory it is laid out for, in 64 pixels
    bool scattered = false;             // its pixels lie in the order of picture memory, not in rows
    std::span<const std::byte> pixels;
    std::span<const std::byte> palette; // RGBA of 16 or 256 colours

    std::size_t pixel_bytes() const { return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * static_cast<std::size_t>(bits) / 8; }
    std::size_t palette_bytes() const { return bits == 4 ? 64 : bits == 8 ? 1024 : 0; }
};

// rgba: width * height * 4 bytes. Alpha comes out with 255 as all of it. False: the picture's parts are too short.
bool unpack_picture(const PackedPicture &picture, std::span<std::uint8_t> rgba);

} // namespace disc
