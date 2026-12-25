// Pictures in ordinary memory, rows from the top.
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

#include "core/files.h"
#include "core/result.h"

namespace core {

struct Image {                          // RGBA, a byte each, alpha 255 is opaque, not multiplied into the colours
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;     // width * height * 4
};

struct FloatImage {                     // one number a pixel (a depth picture)
    int width = 0;
    int height = 0;
    std::vector<float> values;
};

// 8 or 16 bits a channel, grey, RGB, RGBA or indexed, not interlaced.
Result<Image> decode_png(std::span<const std::byte> file);
Bytes encode_png(const Image &image, bool with_alpha);
bool write_png(const std::filesystem::path &file, const Image &image, bool with_alpha = false);

} // namespace core
