#include "import/sound/picture_blocks.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace disc {
namespace {

// How coarsely each frequency is stored at quality 50, row by row (the movies' own tables).
constexpr std::array<std::int16_t, 64> kBrightnessSteps = {
    12, 12, 15, 19, 25, 34, 40, 48, 12, 12, 18, 22, 27, 44, 47, 46, 17, 18, 21, 26, 35, 46, 52, 47, 18, 20, 24, 28, 40, 61, 59, 51,
    20, 24, 32, 43, 50, 72, 72, 63, 25, 31, 42, 48, 58, 72, 81, 75, 38, 46, 54, 61, 71, 84, 88, 85, 50, 61, 65, 68, 79, 78, 86, 91};

int colour_step(std::size_t row, std::size_t column)
{
    constexpr int kCorner[4][4] = {{12, 16, 24, 47}, {16, 21, 26, 66}, {24, 26, 56, 99}, {47, 66, 99, 99}};
    return row < 4 && column < 4 ? kCorner[row][column] : 99;
}

constexpr std::array<std::uint8_t, 64> make_order()                     // diagonal by diagonal, there and back
{
    std::array<std::uint8_t, 64> order = {};
    int row = 0, column = 0;
    for (std::size_t n = 0; n < 64; ++n) {
        order[n] = static_cast<std::uint8_t>(row * 8 + column);
        const bool up = (row + column) % 2 == 0;
        if (up && column == 7) ++row;
        else if (up && row == 0) ++column;
        else if (!up && row == 7) ++column;
        else if (!up && column == 0) ++row;
        else row += up ? -1 : 1, column += up ? 1 : -1;
    }
    std::swap(order[3], order[4]);                                      // the first four are the lowest square, so that it can go alone
    return order;
}
constexpr std::array<std::uint8_t, 64> kOrder = make_order();

constexpr int part_of(int value, int of_256) { return (value * of_256) >> 8; }

// The eight-point inverse cosine transform in its quick form (Arai, Agui, Nakajima), in whole numbers as the game has it.
std::array<int, 8> transform(const std::array<int, 8> &in)
{
    const int sum = in[0] + in[4], difference = in[0] - in[4], pair = in[2] + in[6];
    const int turned = part_of(in[2] - in[6], 362) - pair;
    const int even[4] = {sum + pair, difference + turned, difference - turned, sum - pair};

    const int a = in[5] + in[3], b = in[5] - in[3], c = in[1] + in[7], d = in[1] - in[7];
    const int both = part_of(b + d, 473);
    const int odd0 = c + a;
    const int odd1 = part_of(b, -669) + both - odd0;
    const int odd2 = part_of(c - a, 362) - odd1;
    const int odd3 = part_of(d, 277) - both + odd2;
    return {even[0] + odd0, even[1] + odd1, even[2] + odd2, even[3] - odd3, even[3] + odd3, even[2] - odd2, even[1] - odd1, even[0] - odd0};
}

std::uint8_t to_byte(int v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 255)); }

} // namespace

BlockScale make_scale(PlaneKind kind, int quality)
{
    quality = std::clamp(quality, 1, 100);
    const int percent = quality < 50 ? 5000 / quality : 200 - quality * 2;
    BlockScale scale;
    for (std::size_t row = 0; row < 8; ++row)
        for (std::size_t column = 0; column < 8; ++column) {
            const int step = kind == PlaneKind::brightness ? kBrightnessSteps[row * 8 + column] : colour_step(row, column);
            const int at_quality = std::clamp((step * percent + 50) / 100, 1, 32767);
            // the quick transform leaves out a factor of each row and column: it is taken in here
            const auto factor = [](std::size_t n) { return n ? std::numbers::sqrt2 * std::cos(static_cast<double>(n) * std::numbers::pi / 16) : 1.0; };
            const int left_out = static_cast<int>(std::lround(factor(row) * factor(column) * 16384));
            scale[row * 8 + column] = static_cast<std::int16_t>((at_quality * left_out + 2048) >> 12);
        }
    return scale;
}

std::size_t place_in_picture_order(std::size_t coded) { return kOrder[coded]; }

void draw_block(const std::array<std::int16_t, 64> &frequencies, const BlockScale &scale, std::uint8_t *to, std::size_t stride, bool add)
{
    std::array<std::array<int, 8>, 8> columns;
    for (std::size_t column = 0; column < 8; ++column) {
        std::array<int, 8> in;
        for (std::size_t row = 0; row < 8; ++row) in[row] = frequencies[row * 8 + column] * scale[row * 8 + column];
        columns[column] = transform(in);
    }
    for (std::size_t row = 0; row < 8; ++row, to += stride) {
        std::array<int, 8> in;
        for (std::size_t column = 0; column < 8; ++column) in[column] = columns[column][row];
        const std::array<int, 8> out = transform(in);
        for (std::size_t column = 0; column < 8; ++column) to[column] = to_byte((out[column] >> 5) + (add ? to[column] : 128));
    }
}

} // namespace disc
