#include "import/sound/movie_pictures.h"

#include <algorithm>
#include <cstring>

#include "core/bytes.h"

namespace disc {
namespace {

constexpr std::size_t kBlocks = 6;                      // of a square: four of brightness, one of each colour difference
constexpr std::size_t kHeadBytes = 4;

// How much of a block's frequencies is stored.
constexpr std::array<std::size_t, 4> kStored = {0, 1, 4, 64};
constexpr std::array<std::size_t, 4> kFourPlaces = {0, 1, 8, 9};

std::size_t plane_of(std::size_t block) { return block < 4 ? 0 : block - 3; }

} // namespace

struct MoviePictures::Reader {
    std::span<const std::byte> kinds;                   // two bits a block
    std::size_t block = 0;
    std::span<const std::int16_t> row;                  // frequencies left
    std::array<BlockScale, 2> whole, correction;        // brightness, colour

    std::size_t kind(std::size_t n) const { return n / 4 < kinds.size() ? (std::to_integer<std::size_t>(kinds[n / 4]) >> (n % 4 * 2)) & 3 : 0; }
};

MoviePictures::MoviePictures(int width, int height)
    : width_(static_cast<std::size_t>(width)), height_(static_cast<std::size_t>(height)), row_(width_ / 16 * kBlocks * 64),
      moves_(width_ / 16 * (height_ / 16) * 2)
{
    for (Planes *p : {&now_, &before_}) {
        p->of[0].assign(width_ * height_, 0);
        p->of[1].assign(width_ * height_ / 4, 128);
        p->of[2].assign(width_ * height_ / 4, 128);
    }
}

void MoviePictures::draw_square(Reader &in, Square at, bool add)
{
    for (std::size_t b = 0; b < kBlocks; ++b, ++in.block) {
        const std::size_t plane = plane_of(b), kind = in.kind(in.block), across = stride(plane);
        const std::size_t x = plane ? at.x / 2 : at.x + b % 2 * 8, y = plane ? at.y / 2 : at.y + b / 2 * 8;
        const std::size_t stored = std::min(kStored[kind], in.row.size());
        if (kind == 0 && add) continue;
        std::array<std::int16_t, 64> frequencies = {};
        for (std::size_t i = 0; i < stored; ++i) frequencies[kind == 3 ? place_in_picture_order(i) : kFourPlaces[i]] = in.row[i];
        in.row = in.row.subspan(stored);
        const auto &scales = add ? in.correction : in.whole;
        draw_block(frequencies, scales[plane ? 1 : 0], now_.of[plane].data() + y * across + x, across, add);
    }
}

bool MoviePictures::move_square(Square at, int by_x, int by_y)
{
    const auto x = static_cast<std::ptrdiff_t>(at.x) + by_x, y = static_cast<std::ptrdiff_t>(at.y) + by_y;
    if (x < 0 || y < 0 || x + 16 > static_cast<std::ptrdiff_t>(width_) || y + 16 > static_cast<std::ptrdiff_t>(height_)) return false;
    for (std::size_t plane = 0; plane < 3; ++plane) {
        const std::size_t part = plane ? 2 : 1, size = 16 / part, across = stride(plane);
        const std::size_t from = static_cast<std::size_t>(y) / part * across + static_cast<std::size_t>(x) / part;
        const std::size_t to = at.y / part * across + at.x / part;
        for (std::size_t r = 0; r < size; ++r) std::memcpy(now_.of[plane].data() + to + r * across, before_.of[plane].data() + from + r * across, size);
    }
    return true;
}

bool MoviePictures::decode(std::span<const std::byte> packed)
{
    if (packed.size() < kHeadBytes + 2) return false;
    const int quality = *core::read_at<std::int8_t>(packed, 0), finer = *core::read_at<std::int8_t>(packed, 1);
    const bool whole = packed[2] == std::byte{} && packed[3] == std::byte{};
    const std::span<const std::byte> body = packed.subspan(kHeadBytes);
    const std::size_t squares = width_ / 16 * (height_ / 16), marks_bytes = (squares + 3) / 4;
    const std::size_t lead = whole ? 2 : marks_bytes + 4;
    const auto kinds_bytes = *core::read_at<std::int16_t>(body, 0);
    if (kinds_bytes < 0 || lead + static_cast<std::size_t>(kinds_bytes) > body.size()) return false;

    Reader in;
    in.kinds = body.subspan(lead, static_cast<std::size_t>(kinds_bytes));
    in.whole = {make_scale(PlaneKind::brightness, quality), make_scale(PlaneKind::colour, quality)};
    in.correction = {make_scale(PlaneKind::brightness, quality + finer), make_scale(PlaneKind::colour, quality + finer)};
    PictureBits bits(body.subspan(lead + in.kinds.size()));
    std::span<const std::byte> marks;                   // of each square: bit 0..3 moved, bit 4..7 without a correction
    std::size_t moves = 0, move = 0;
    if (!whole) {
        const auto count = *core::read_at<std::int16_t>(body, 2);
        if (count < 0 || static_cast<std::size_t>(count) > squares) return false;
        moves = static_cast<std::size_t>(count);
        marks = body.subspan(4, marks_bytes);
        bits.numbers(std::span(moves_).first(moves * 2));
    }

    for (std::size_t y = 0, square = 0; y < height_; y += 16) {
        const std::size_t stored = bits.take(16);
        const std::size_t drawn = whole ? width_ / 16 : bits.take(8);   // squares of the row that have blocks of their own
        if (stored > row_.size() || drawn > width_ / 16) return false;
        std::fill(row_.begin(), row_.end(), std::int16_t{0});
        bits.numbers(std::span(row_).first(stored));
        // the first frequency of a block is written as the difference from the block before it in the same plane
        std::array<std::int16_t, 3> level = {};
        for (std::size_t b = 0, at = 0; b < drawn * kBlocks; ++b) {
            const std::size_t length = kStored[in.kind(in.block + b)];
            if (length == 0) continue;
            std::int16_t &before = level[plane_of(b % kBlocks)];
            before = row_[at] = static_cast<std::int16_t>(row_[at] + before);
            at += length;
        }
        in.row = row_;
        for (std::size_t x = 0; x < width_; x += 16, ++square) {
            const unsigned mark = whole ? 0 : std::to_integer<unsigned>(marks[square / 4]) >> (square % 4);
            if (mark & 1) {
                if (move == moves || !move_square({x, y}, moves_[move * 2], moves_[move * 2 + 1])) return false;
                ++move;
                if (!(mark & 16)) draw_square(in, {x, y}, true);
            } else {
                draw_square(in, {x, y}, false);
            }
        }
    }
    std::swap(now_, before_);                           // the finished picture is `before_` from here on
    return true;
}

void MoviePictures::write_rgba(std::span<std::uint8_t> rgba) const
{
    const auto to_byte = [](int v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 255)); };
    if (rgba.size() < width_ * height_ * 4) return;
    for (std::size_t y = 0; y < height_; ++y) {
        const std::uint8_t *light = before_.of[0].data() + y * width_;
        const std::uint8_t *blue = before_.of[1].data() + y / 2 * (width_ / 2), *red = before_.of[2].data() + y / 2 * (width_ / 2);
        std::uint8_t *to = rgba.data() + (height_ - 1 - y) * width_ * 4;
        for (std::size_t x = 0; x < width_; ++x, to += 4) {
            const int l = light[x], b = blue[x / 2] - 128, r = red[x / 2] - 128;
            to[0] = to_byte(l + r * 359 / 256);
            to[1] = to_byte(l + (b * -88 - r * 183) / 256);
            to[2] = to_byte(l + b * 454 / 256);
            to[3] = 255;
        }
    }
}

} // namespace disc
