#include <array>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>

#include "core/big_block.h"
#include "core/bytes.h"
#include "core/deflate.h"
#include "core/image.h"

namespace core {
namespace {

constexpr std::array<std::uint8_t, 8> kSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

std::uint32_t big_endian(std::span<const std::byte> b, std::size_t at)
{
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v = v << 8 | std::to_integer<std::uint32_t>(b[at + i]);
    return v;
}

void put_big_endian(Bytes &out, std::uint32_t v)
{
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>(v >> shift & 255u));
}

void put_chunk(Bytes &out, const char *kind, std::span<const std::byte> body)
{
    put_big_endian(out, static_cast<std::uint32_t>(body.size()));
    const std::size_t from = out.size();
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>(kind[i]));
    out.insert(out.end(), body.begin(), body.end());
    put_big_endian(out, crc32(std::span(out).subspan(from)));
}

int paeth(int a, int b, int c)
{
    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

struct Header {
    int width = 0, height = 0, depth = 0, colour = 0;
    int channels() const { return colour == 2 ? 3 : colour == 4 ? 2 : colour == 6 ? 4 : 1; }
};

bool undo_filters(Bytes &raw, std::size_t row_bytes, std::size_t step, int height)
{
    for (std::size_t y = 0; y < static_cast<std::size_t>(height); ++y) {
        std::byte *row = raw.data() + y * (row_bytes + 1);
        const int filter = std::to_integer<int>(row[0]);
        if (filter > 4) return false;
        std::byte *line = row + 1;
        const std::byte *up = y ? line - (row_bytes + 1) : nullptr;
        for (std::size_t i = 0; i < row_bytes; ++i) {
            const int a = i >= step ? std::to_integer<int>(line[i - step]) : 0;
            const int b = up ? std::to_integer<int>(up[i]) : 0;
            const int c = up && i >= step ? std::to_integer<int>(up[i - step]) : 0;
            const int add = filter == 1 ? a : filter == 2 ? b : filter == 3 ? (a + b) / 2 : filter == 4 ? paeth(a, b, c) : 0;
            line[i] = static_cast<std::byte>(std::to_integer<int>(line[i]) + add);
        }
    }
    return true;
}

} // namespace

Result<Image> decode_png(std::span<const std::byte> file)
{
    if (file.size() < 33 || std::memcmp(file.data(), kSignature.data(), kSignature.size()) != 0) return Error{"not a PNG"};
    Header head;
    Bytes packed;
    std::array<std::array<std::uint8_t, 4>, 256> palette{};
    for (auto &p : palette) p = {0, 0, 0, 255};
    std::optional<std::array<int, 3>> clear;            // the colour that is transparent, in a file without alpha
    for (std::size_t at = 8; at + 12 <= file.size();) {
        const std::size_t size = big_endian(file, at);
        if (size > file.size() - at - 12) return Error{"a PNG cut short"};
        std::array<char, 4> letters;
        std::memcpy(letters.data(), &file[at + 4], letters.size());
        const std::string_view kind(letters.data(), letters.size());
        const auto body = file.subspan(at + 8, size);
        auto byte = [&](std::size_t i) { return std::to_integer<std::uint8_t>(body[i]); };
        if (kind == "IHDR" && size >= 13) {
            head = {static_cast<int>(big_endian(body, 0)), static_cast<int>(big_endian(body, 4)), byte(8), byte(9)};
            if (byte(12) != 0) return Error{"an interlaced PNG"};
        } else if (kind == "PLTE") {
            for (std::size_t i = 0; i < size / 3 && i < 256; ++i)
                for (std::size_t c = 0; c < 3; ++c) palette[i][c] = byte(i * 3 + c);
        } else if (kind == "tRNS") {
            if (head.colour == 3)
                for (std::size_t i = 0; i < size && i < 256; ++i) palette[i][3] = byte(i);
            else if (head.colour == 2 && size >= 6)
                clear = {byte(0) << 8 | byte(1), byte(2) << 8 | byte(3), byte(4) << 8 | byte(5)};
        } else if (kind == "IDAT") {
            packed.insert(packed.end(), body.begin(), body.end());
        } else if (kind == "IEND") {
            break;
        }
        at += 12 + size;
    }
    const bool small_indexed = head.colour == 3 || head.colour == 0;
    if (head.width <= 0 || head.height <= 0 || head.width > 16384 || head.height > 16384) return Error{"a PNG of a size not taken"};
    if (!(head.depth == 8 || head.depth == 16 || (small_indexed && (head.depth == 1 || head.depth == 2 || head.depth == 4))))
        return Error{"a PNG of a depth not taken"};
    const std::size_t bits = static_cast<std::size_t>(head.channels() * head.depth);
    const std::size_t row_bytes = (static_cast<std::size_t>(head.width) * bits + 7) / 8;
    Result<Bytes> raw = zlib_unpack(packed, (row_bytes + 1) * static_cast<std::size_t>(head.height));
    if (!raw) return Error{raw.error()};
    if (!undo_filters(*raw, row_bytes, std::max<std::size_t>(1, bits / 8), head.height)) return Error{"a broken PNG"};

    Image out{head.width, head.height, std::vector<std::uint8_t>(static_cast<std::size_t>(head.width) * static_cast<std::size_t>(head.height) * 4)};
    std::uint8_t *to = out.rgba.data();
    for (std::size_t y = 0; y < static_cast<std::size_t>(head.height); ++y) {
        const std::byte *line = raw->data() + y * (row_bytes + 1) + 1;
        for (std::size_t x = 0; x < static_cast<std::size_t>(head.width); ++x, to += 4) {
            auto sample = [&](std::size_t c) {
                const std::size_t i = x * static_cast<std::size_t>(head.channels()) + c;
                if (head.depth == 16) return std::to_integer<int>(line[i * 2]) << 8 | std::to_integer<int>(line[i * 2 + 1]);
                if (head.depth == 8) return std::to_integer<int>(line[i]);
                const std::size_t d = static_cast<std::size_t>(head.depth);
                return std::to_integer<int>(line[i * d / 8]) >> (8 - d - i * d % 8) & ((1 << d) - 1);
            };
            auto level = [&](int v) {
                return static_cast<std::uint8_t>(head.depth == 16 ? v >> 8 : head.depth == 8 ? v : v * 255 / ((1 << head.depth) - 1));
            };
            if (head.colour == 3) {
                std::memcpy(to, palette[static_cast<std::size_t>(sample(0))].data(), 4);
            } else if (head.colour == 0 || head.colour == 4) {
                to[0] = to[1] = to[2] = level(sample(0));
                to[3] = head.colour == 4 ? level(sample(1)) : std::uint8_t{255};
            } else {
                for (std::size_t c = 0; c < 3; ++c) to[c] = level(sample(c));
                to[3] = head.colour == 6 ? level(sample(3)) : std::uint8_t{255};
                if (clear && sample(0) == (*clear)[0] && sample(1) == (*clear)[1] && sample(2) == (*clear)[2]) to[3] = 0;
            }
        }
    }
    return out;
}

Bytes encode_png(const Image &image, bool with_alpha)
{
    const BigBlockOwner owner(BigBlock::picture_packed);
    const std::size_t channels = with_alpha ? 4 : 3, width = static_cast<std::size_t>(image.width), height = static_cast<std::size_t>(image.height);
    const std::size_t row_bytes = width * channels;
    Bytes raw((row_bytes + 1) * height);
    for (std::size_t y = 0; y < height; ++y) {
        std::byte *line = raw.data() + y * (row_bytes + 1);
        *line++ = std::byte{1};                         // each byte less the one a pixel before
        const std::uint8_t *from = image.rgba.data() + y * width * 4;
        for (std::size_t x = 0; x < width; ++x)
            for (std::size_t c = 0; c < channels; ++c)
                *line++ = static_cast<std::byte>(from[x * 4 + c] - (x ? from[(x - 1) * 4 + c] : 0));
    }
    Bytes out;
    for (std::uint8_t b : kSignature) out.push_back(std::byte{b});
    Bytes head;
    put_big_endian(head, static_cast<std::uint32_t>(image.width));
    put_big_endian(head, static_cast<std::uint32_t>(image.height));
    for (int v : {8, with_alpha ? 6 : 2, 0, 0, 0}) head.push_back(static_cast<std::byte>(v));
    put_chunk(out, "IHDR", head);
    put_chunk(out, "IDAT", zlib_pack(raw));
    put_chunk(out, "IEND", {});
    return out;
}

bool write_png(const std::filesystem::path &file, const Image &image, bool with_alpha)
{
    return write_file(file, encode_png(image, with_alpha));
}

} // namespace core
