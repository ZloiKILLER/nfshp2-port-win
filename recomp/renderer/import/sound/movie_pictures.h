// The disc's movie pictures: whole ones, and ones made of moved pieces of the picture before with corrections on top.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "import/sound/picture_bits.h"
#include "import/sound/picture_blocks.h"

namespace disc {

class MoviePictures {
public:
    MoviePictures(int width, int height);               // multiples of 16

    bool decode(std::span<const std::byte> packed);     // false: it cannot be read, the picture before stays
    void write_rgba(std::span<std::uint8_t> rgba) const;            // rows from the top

private:
    // Brightness and two colour differences of half the size, the bottom row first.
    struct Planes {
        std::array<std::vector<std::uint8_t>, 3> of;
    };
    struct Reader;
    struct Square {                                     // 16x16 pixels
        std::size_t x, y;
    };
    void draw_square(Reader &in, Square at, bool add);
    bool move_square(Square at, int by_x, int by_y);
    std::size_t stride(std::size_t plane) const { return plane ? width_ / 2 : width_; }

    std::size_t width_, height_;
    Planes now_, before_;
    std::vector<std::int16_t> row_;                     // the frequencies of a row of squares
    std::vector<std::int16_t> moves_;
};

} // namespace disc
