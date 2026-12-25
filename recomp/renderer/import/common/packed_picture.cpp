#include "import/common/packed_picture.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace disc {
namespace {

// Picture memory: pages of 32 blocks of 256 bytes. Within a page the blocks, and within a block the pixels, lie in an order of their own
// for each pixel size. A packed picture of 4 or 8 bits was sent there as one of 32 bits, so its bytes on the disc are in the order that
// undoes the 32-bit one.
constexpr std::uint8_t kBlocksWide[4][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21},
    {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},
    {10, 11, 14, 15, 26, 27, 30, 31},
};
constexpr std::uint8_t kBlocksTall[8][4] = {
    {0, 2, 8, 10},
    {1, 3, 9, 11},
    {4, 6, 12, 14},
    {5, 7, 13, 15},
    {16, 18, 24, 26},
    {17, 19, 25, 27},
    {20, 22, 28, 30},
    {21, 23, 29, 31},
};
constexpr std::uint8_t kPixels32[8][8] = {
    {0, 1, 4, 5, 8, 9, 12, 13},
    {2, 3, 6, 7, 10, 11, 14, 15},
    {16, 17, 20, 21, 24, 25, 28, 29},
    {18, 19, 22, 23, 26, 27, 30, 31},
    {32, 33, 36, 37, 40, 41, 44, 45},
    {34, 35, 38, 39, 42, 43, 46, 47},
    {48, 49, 52, 53, 56, 57, 60, 61},
    {50, 51, 54, 55, 58, 59, 62, 63},
};
constexpr std::uint8_t kPixels8[16][16] = {
    {0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54},
    {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
    {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23},
    {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
    {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86},
    {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
    {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119},
    {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127},
    {128, 132, 144, 148, 160, 164, 176, 180, 130, 134, 146, 150, 162, 166, 178, 182},
    {136, 140, 152, 156, 168, 172, 184, 188, 138, 142, 154, 158, 170, 174, 186, 190},
    {161, 165, 177, 181, 129, 133, 145, 149, 163, 167, 179, 183, 131, 135, 147, 151},
    {169, 173, 185, 189, 137, 141, 153, 157, 171, 175, 187, 191, 139, 143, 155, 159},
    {224, 228, 240, 244, 192, 196, 208, 212, 226, 230, 242, 246, 194, 198, 210, 214},
    {232, 236, 248, 252, 200, 204, 216, 220, 234, 238, 250, 254, 202, 206, 218, 222},
    {193, 197, 209, 213, 225, 229, 241, 245, 195, 199, 211, 215, 227, 231, 243, 247},
    {201, 205, 217, 221, 233, 237, 249, 253, 203, 207, 219, 223, 235, 239, 251, 255},
};
constexpr std::uint16_t kPixels4[16][32] = {
    {0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106, 4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110},
    {16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122, 20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126},
    {65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43, 69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47},
    {81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59, 85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63},
    {192, 200, 224, 232, 128, 136, 160, 168, 194, 202, 226, 234, 130, 138, 162, 170, 196, 204, 228, 236, 132, 140, 164, 172, 198, 206, 230, 238, 134, 142, 166, 174},
    {208, 216, 240, 248, 144, 152, 176, 184, 210, 218, 242, 250, 146, 154, 178, 186, 212, 220, 244, 252, 148, 156, 180, 188, 214, 222, 246, 254, 150, 158, 182, 190},
    {129, 137, 161, 169, 193, 201, 225, 233, 131, 139, 163, 171, 195, 203, 227, 235, 133, 141, 165, 173, 197, 205, 229, 237, 135, 143, 167, 175, 199, 207, 231, 239},
    {145, 153, 177, 185, 209, 217, 241, 249, 147, 155, 179, 187, 211, 219, 243, 251, 149, 157, 181, 189, 213, 221, 245, 253, 151, 159, 183, 191, 215, 223, 247, 255},
    {256, 264, 288, 296, 320, 328, 352, 360, 258, 266, 290, 298, 322, 330, 354, 362, 260, 268, 292, 300, 324, 332, 356, 364, 262, 270, 294, 302, 326, 334, 358, 366},
    {272, 280, 304, 312, 336, 344, 368, 376, 274, 282, 306, 314, 338, 346, 370, 378, 276, 284, 308, 316, 340, 348, 372, 380, 278, 286, 310, 318, 342, 350, 374, 382},
    {321, 329, 353, 361, 257, 265, 289, 297, 323, 331, 355, 363, 259, 267, 291, 299, 325, 333, 357, 365, 261, 269, 293, 301, 327, 335, 359, 367, 263, 271, 295, 303},
    {337, 345, 369, 377, 273, 281, 305, 313, 339, 347, 371, 379, 275, 283, 307, 315, 341, 349, 373, 381, 277, 285, 309, 317, 343, 351, 375, 383, 279, 287, 311, 319},
    {448, 456, 480, 488, 384, 392, 416, 424, 450, 458, 482, 490, 386, 394, 418, 426, 452, 460, 484, 492, 388, 396, 420, 428, 454, 462, 486, 494, 390, 398, 422, 430},
    {464, 472, 496, 504, 400, 408, 432, 440, 466, 474, 498, 506, 402, 410, 434, 442, 468, 476, 500, 508, 404, 412, 436, 444, 470, 478, 502, 510, 406, 414, 438, 446},
    {385, 393, 417, 425, 449, 457, 481, 489, 387, 395, 419, 427, 451, 459, 483, 491, 389, 397, 421, 429, 453, 461, 485, 493, 391, 399, 423, 431, 455, 463, 487, 495},
    {401, 409, 433, 441, 465, 473, 497, 505, 403, 411, 435, 443, 467, 475, 499, 507, 405, 413, 437, 445, 469, 477, 501, 509, 407, 415, 439, 447, 471, 479, 503, 511},
};

constexpr std::size_t kPageBytes = 8192;

struct Place {
    std::size_t byte = 0;
    bool high = false;                  // 4 bits: the upper half of the byte
};

Place place_of(int bits, std::size_t buffer_width, std::size_t x, std::size_t y)
{
    if (bits == 8) {
        const std::size_t block = (y / 64 * (buffer_width / 2) + x / 128) * 32 + kBlocksWide[y / 16 % 4][x / 16 % 8];
        return {block * 256 + kPixels8[y % 16][x % 16], false};
    }
    if (bits == 4) {
        const std::size_t block = (y / 128 * (buffer_width / 2) + x / 128) * 32 + kBlocksTall[y / 16 % 8][x / 32 % 4];
        const std::size_t half = block * 512 + kPixels4[y % 16][x % 32];
        return {half / 2, half % 2 != 0};
    }
    const std::size_t block = (y / 32 * buffer_width + x / 64) * 32 + kBlocksWide[y / 8 % 4][x / 8 % 8];
    return {(block * 64 + kPixels32[y % 8][x % 8]) * 4, false};
}

// The bytes as they lie in picture memory once the picture has been sent there.
std::vector<std::uint8_t> laid_out(const PackedPicture &p)
{
    const std::size_t width = static_cast<std::size_t>(p.width) / 2, height = static_cast<std::size_t>(p.height) / (p.bits == 8 ? 2 : 4);
    const std::size_t buffer = static_cast<std::size_t>(p.buffer_width) / 2;
    const std::size_t pages = (height + 31) / 32 * std::max<std::size_t>(buffer, 1) + (width + 63) / 64;
    std::vector<std::uint8_t> memory(pages * kPageBytes);
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x) std::memcpy(&memory[place_of(32, buffer, x, y).byte], &p.pixels[(y * width + x) * 4], 4);
    return memory;
}

// The console's alpha: 128 is all of it.
std::uint8_t full_alpha(std::uint8_t a) { return static_cast<std::uint8_t>(std::min(255, (a * 255 + 64) / 128)); }

// Palettes of 256 are stored with entries 8 to 15 and 16 to 23 of each 32 changed over.
std::size_t palette_place(std::size_t i) { return (i & 0x18) == 0x08 || (i & 0x18) == 0x10 ? i ^ 0x18 : i; }

} // namespace

bool unpack_picture(const PackedPicture &p, std::span<std::uint8_t> rgba)
{
    const std::size_t width = static_cast<std::size_t>(std::max(p.width, 0)), height = static_cast<std::size_t>(std::max(p.height, 0));
    if ((p.bits != 4 && p.bits != 8 && p.bits != 32) || p.pixels.size() < p.pixel_bytes() || p.palette.size() < p.palette_bytes()) return false;
    if (rgba.size() < width * height * 4 || p.buffer_width < 0) return false;
    if (p.bits == 32) {
        for (std::size_t i = 0; i < width * height * 4; ++i) {
            const std::uint8_t v = std::to_integer<std::uint8_t>(p.pixels[i]);
            rgba[i] = i % 4 == 3 ? full_alpha(v) : v;
        }
        return true;
    }
    std::array<std::array<std::uint8_t, 4>, 256> colours{};
    for (std::size_t i = 0; i < p.palette_bytes() / 4; ++i) {
        std::memcpy(colours[i].data(), &p.palette[(p.bits == 8 ? palette_place(i) : i) * 4], 4);
        colours[i][3] = full_alpha(colours[i][3]);
    }
    const std::vector<std::uint8_t> memory = p.scattered ? laid_out(p) : std::vector<std::uint8_t>{};
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x) {
            Place at;
            if (p.scattered) at = place_of(p.bits, static_cast<std::size_t>(p.buffer_width), x, y);
            else at = p.bits == 8 ? Place{y * width + x, false} : Place{(y * width + x) / 2, (y * width + x) % 2 != 0};
            const std::size_t end = p.scattered ? memory.size() : p.pixels.size();
            if (at.byte >= end) return false;
            const std::uint8_t v = p.scattered ? memory[at.byte] : std::to_integer<std::uint8_t>(p.pixels[at.byte]);
            const std::size_t number = p.bits == 8 ? v : at.high ? v >> 4 : v & 15;
            std::memcpy(&rgba[(y * width + x) * 4], colours[number].data(), 4);
        }
    return true;
}

} // namespace disc
