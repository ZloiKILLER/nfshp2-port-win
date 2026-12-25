#include "core/deflate.h"

#include <algorithm>
#include <array>

#include "core/bytes.h"

namespace core {
namespace {

constexpr std::array<std::uint32_t, 256> make_crc_table()
{
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    return table;
}
constexpr std::array<std::uint32_t, 256> kCrcTable = make_crc_table();

constexpr std::array<std::uint16_t, 29> kLengthBase{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<std::uint8_t, 29> kLengthExtra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<std::uint16_t, 30> kDistanceBase{1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::array<std::uint8_t, 30> kDistanceExtra{0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

struct BitReader {
    std::span<const std::byte> bytes;
    std::size_t at = 0;
    std::uint32_t hold = 0;
    int count = 0;
    bool ran_out = false;

    int bits(int n)
    {
        while (count < n) {
            if (at >= bytes.size()) {
                ran_out = true;
                return 0;
            }
            hold |= std::to_integer<std::uint32_t>(bytes[at++]) << count;
            count += 8;
        }
        const int value = static_cast<int>(hold & ((1u << n) - 1u));
        hold >>= n;
        count -= n;
        return value;
    }
};

struct Huffman {
    std::array<std::uint16_t, 16> counts{};
    std::array<std::uint16_t, 288> symbols{};

    void build(std::span<const std::uint8_t> lengths)
    {
        counts.fill(0);
        for (std::uint8_t l : lengths) ++counts[l];
        counts[0] = 0;
        std::array<std::uint16_t, 16> first{};
        for (std::size_t i = 1; i < 16; ++i) first[i] = static_cast<std::uint16_t>(first[i - 1] + counts[i - 1]);
        for (std::size_t s = 0; s < lengths.size(); ++s)
            if (lengths[s]) symbols[first[lengths[s]]++] = static_cast<std::uint16_t>(s);
    }

    int next(BitReader &in) const                       // -1: no such code
    {
        int code = 0, first = 0, index = 0;
        for (std::size_t length = 1; length < 16; ++length) {
            code |= in.bits(1);
            if (in.ran_out) return -1;
            const int n = counts[length];
            if (code - n < first) return symbols[static_cast<std::size_t>(index + (code - first))];
            index += n;
            first = (first + n) << 1;
            code <<= 1;
        }
        return -1;
    }
};

bool read_tables(BitReader &in, Huffman &literals, Huffman &distances)
{
    const int n_literal = in.bits(5) + 257, n_distance = in.bits(5) + 1, n_code = in.bits(4) + 4;
    static constexpr std::array<std::uint8_t, 19> kOrder{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::array<std::uint8_t, 19> code_lengths{};
    for (int i = 0; i < n_code; ++i) code_lengths[kOrder[static_cast<std::size_t>(i)]] = static_cast<std::uint8_t>(in.bits(3));
    Huffman codes;
    codes.build(code_lengths);
    std::vector<std::uint8_t> lengths;
    const std::size_t total = static_cast<std::size_t>(n_literal + n_distance);
    while (lengths.size() < total) {
        const int s = codes.next(in);
        if (s < 0) return false;
        if (s < 16) {
            lengths.push_back(static_cast<std::uint8_t>(s));
            continue;
        }
        if (s == 16 && lengths.empty()) return false;
        const std::uint8_t value = s == 16 ? lengths.back() : std::uint8_t{0};
        const int repeat = s == 16 ? 3 + in.bits(2) : s == 17 ? 3 + in.bits(3) : 11 + in.bits(7);
        lengths.insert(lengths.end(), static_cast<std::size_t>(repeat), value);
    }
    if (lengths.size() != total || in.ran_out || n_literal > 286 || n_distance > 30) return false;
    literals.build(std::span(lengths).first(static_cast<std::size_t>(n_literal)));
    distances.build(std::span(lengths).subspan(static_cast<std::size_t>(n_literal)));
    return true;
}

bool read_codes(BitReader &in, const Huffman &literals, const Huffman &distances, Bytes &out, std::size_t limit)
{
    for (;;) {
        const int s = literals.next(in);
        if (s < 0) return false;
        if (s == 256) return true;
        if (s < 256) {
            if (out.size() >= limit) return false;
            out.push_back(static_cast<std::byte>(s));
            continue;
        }
        const std::size_t l = static_cast<std::size_t>(s - 257);
        if (l >= kLengthBase.size()) return false;
        const std::size_t length = kLengthBase[l] + static_cast<std::size_t>(in.bits(kLengthExtra[l]));
        const int d = distances.next(in);
        if (d < 0 || d >= 30) return false;
        const std::size_t back = kDistanceBase[static_cast<std::size_t>(d)] + static_cast<std::size_t>(in.bits(kDistanceExtra[static_cast<std::size_t>(d)]));
        if (in.ran_out || back > out.size() || length > limit - out.size()) return false;
        for (std::size_t i = 0; i < length; ++i) out.push_back(out[out.size() - back]);
    }
}

struct BitWriter {
    Bytes out;
    std::uint32_t hold = 0;
    int count = 0;

    void bits(std::uint32_t value, int n)
    {
        hold |= value << count;
        count += n;
        while (count >= 8) {
            out.push_back(static_cast<std::byte>(hold & 255u));
            hold >>= 8;
            count -= 8;
        }
    }
    void code(std::uint32_t value, int n)               // a Huffman code: its first bit is the highest
    {
        std::uint32_t turned = 0;
        for (int i = 0; i < n; ++i) turned |= (value >> i & 1u) << (n - 1 - i);
        bits(turned, n);
    }
    void literal(std::uint32_t s)                       // the fixed table of RFC 1951
    {
        if (s < 144) code(0x30 + s, 8);
        else if (s < 256) code(0x190 + s - 144, 9);
        else if (s < 280) code(s - 256, 7);
        else code(0xc0 + s - 280, 8);
    }
};

template <std::size_t N>
std::size_t last_not_above(const std::array<std::uint16_t, N> &bases, std::size_t value)
{
    return static_cast<std::size_t>(std::upper_bound(bases.begin(), bases.end(), value) - bases.begin()) - 1;
}

std::uint32_t adler32(std::span<const std::byte> bytes)
{
    std::uint32_t a = 1, b = 0;
    for (std::byte v : bytes) {
        a = (a + std::to_integer<std::uint32_t>(v)) % 65521u;
        b = (b + a) % 65521u;
    }
    return b << 16 | a;
}

} // namespace

std::uint32_t crc32(std::span<const std::byte> bytes, std::uint32_t before)
{
    std::uint32_t c = ~before;
    for (std::byte b : bytes) c = kCrcTable[(c ^ std::to_integer<std::uint32_t>(b)) & 255u] ^ (c >> 8);
    return ~c;
}

Result<Bytes> zlib_unpack(std::span<const std::byte> packed, std::size_t expected_size)
{
    if (packed.size() < 6 || (std::to_integer<int>(packed[0]) & 15) != 8) return Error{"not a zlib stream"};
    BitReader in{packed.subspan(2)};
    Bytes out;
    out.reserve(expected_size);
    for (bool last = false; !last;) {
        last = in.bits(1) != 0;
        const int kind = in.bits(2);
        bool good = !in.ran_out && kind != 3;
        if (good && kind == 0) {
            in.hold = 0;
            in.count = 0;
            const std::size_t left = in.bytes.size() - in.at;
            std::size_t n = 0;
            if (left >= 4) n = std::to_integer<std::size_t>(in.bytes[in.at]) | std::to_integer<std::size_t>(in.bytes[in.at + 1]) << 8;
            good = left >= 4 && n <= left - 4 && n <= expected_size - out.size();
            if (good) {
                const auto run = in.bytes.subspan(in.at + 4, n);
                out.insert(out.end(), run.begin(), run.end());
                in.at += 4 + n;
            }
        } else if (good) {
            Huffman literals, distances;
            if (kind == 1) {
                std::array<std::uint8_t, 288> l{};
                for (std::size_t i = 0; i < l.size(); ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
                std::array<std::uint8_t, 30> d{};
                d.fill(5);
                literals.build(l);
                distances.build(d);
            } else {
                good = read_tables(in, literals, distances);
            }
            good = good && read_codes(in, literals, distances, out, expected_size);
        }
        if (!good) return Error{"a broken zlib stream"};
    }
    if (out.size() != expected_size) return Error{"a zlib stream of another size"};
    return out;
}

Bytes zlib_pack(std::span<const std::byte> plain)
{
    BitWriter w;
    w.out = {std::byte{0x78}, std::byte{0x01}};
    w.bits(1, 1);                                       // one block, the fixed table
    w.bits(1, 2);
    constexpr std::size_t kSlots = 1u << 15, kWindow = 32768, kLongest = 258;
    std::vector<std::size_t> seen(kSlots, static_cast<std::size_t>(-1));
    for (std::size_t i = 0; i < plain.size();) {
        std::size_t length = 0, back = 0;
        if (plain.size() - i >= 4) {
            const std::uint32_t key = *read_at<std::uint32_t>(plain, i);
            std::size_t &slot = seen[key * 2654435761u >> 17];
            if (slot != static_cast<std::size_t>(-1) && i - slot <= kWindow) {
                const std::size_t most = std::min(kLongest, plain.size() - i);
                while (length < most && plain[slot + length] == plain[i + length]) ++length;
                back = i - slot;
            }
            slot = i;
        }
        if (length >= 4) {
            const std::size_t l = last_not_above(kLengthBase, length), d = last_not_above(kDistanceBase, back);
            w.literal(static_cast<std::uint32_t>(257 + l));
            w.bits(static_cast<std::uint32_t>(length - kLengthBase[l]), kLengthExtra[l]);
            w.code(static_cast<std::uint32_t>(d), 5);
            w.bits(static_cast<std::uint32_t>(back - kDistanceBase[d]), kDistanceExtra[d]);
            i += length;
        } else {
            w.literal(std::to_integer<std::uint32_t>(plain[i++]));
        }
    }
    w.literal(256);
    if (w.count > 0) w.bits(0, 8 - w.count);
    const std::uint32_t sum = adler32(plain);
    for (int shift = 24; shift >= 0; shift -= 8) w.out.push_back(static_cast<std::byte>(sum >> shift & 255u));
    return std::move(w.out);
}

} // namespace core
