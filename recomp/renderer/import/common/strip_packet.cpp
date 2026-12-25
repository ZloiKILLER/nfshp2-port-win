#include "import/common/strip_packet.h"

#include <array>
#include <bit>
#include <vector>

#include "core/bytes.h"
#include "core/math.h"

namespace disc {
namespace {

using Row = std::array<std::uint32_t, 4>;

// The vertex processor's memory after the packet's unpack orders: rows of four words.
struct Memory {
    std::array<Row, 256> rows{};
    bool has_normals = false;
};

constexpr std::size_t kSeeds = 1, kPositions = 2, kUvs = 32, kColours = 52, kNormals = 92;       // rows
constexpr int kMostVertices = 30;

std::uint32_t widened(std::span<const std::byte> data, std::size_t at, int size_code, bool is_unsigned)
{
    if (size_code == 0) return core::read_at<std::uint32_t>(data, at).value_or(0);
    if (size_code == 1) {
        const std::uint16_t v = core::read_at<std::uint16_t>(data, at).value_or(0);
        return is_unsigned ? v : static_cast<std::uint32_t>(std::int32_t{std::bit_cast<std::int16_t>(v)});
    }
    const std::uint8_t v = core::read_at<std::uint8_t>(data, at).value_or(0);
    return is_unsigned ? v : static_cast<std::uint32_t>(std::int32_t{std::bit_cast<std::int8_t>(v)});
}

bool run_orders(std::span<const std::byte> packet, Memory &memory)
{
    std::size_t at = 0;
    while (at + 4 <= packet.size()) {
        const std::uint32_t order = *core::read_at<std::uint32_t>(packet, at);
        at += 4;
        const std::uint32_t command = order >> 24 & 0x7f, count_byte = order >> 16 & 0xff, immediate = order & 0xffff;
        if ((command & 0x60) != 0x60) {                                 // not an unpack
            if (command == 0x14 || command == 0x15 || command == 0x17) return true;            // the processor's program starts
            continue;
        }
        const std::size_t fields = (command >> 2 & 3) + 1, count = count_byte ? count_byte : 256, row = immediate & 0x3ff;
        const int size_code = static_cast<int>(command & 3);
        const bool is_unsigned = (immediate >> 14 & 1) != 0, packed_colour = size_code == 3;
        const std::size_t bytes = packed_colour ? count * 2 : count * fields * (std::size_t{4} >> size_code);
        const std::size_t whole = (bytes + 3) / 4 * 4;
        if (whole > packet.size() - at || row + count > memory.rows.size()) return false;
        const auto data = packet.subspan(at, whole);
        if (row == kNormals) memory.has_normals = true;
        for (std::size_t i = 0; i < count; ++i) {
            if (packed_colour) {
                memory.rows[row + i][0] = core::read_at<std::uint16_t>(data, i * 2).value_or(0);
                continue;
            }
            for (std::size_t f = 0; f < fields; ++f)
                memory.rows[row + i][f] = widened(data, (i * fields + f) * (std::size_t{4} >> size_code), size_code, is_unsigned);
        }
        at += whole;
    }
    return true;
}

// Which vertices only begin a new run of triangles. The processor rolls them from seeds with a shift register.
std::array<bool, kMostVertices + 10> silent_vertices(const Row &seeds, int loops, int count)
{
    std::array<bool, kMostVertices + 10> silent;
    silent.fill(true);
    std::uint32_t roll = seeds[0] & 0x7fffff;
    int v = 0;
    for (int loop = 11 - loops, first = 1; loop <= 11; ++loop, first = 0) {
        if (loop == 0) roll = seeds[0] & 0x7fffff;
        if (loop == 4) roll = seeds[2] & 0x7fffff;
        if (loop == 8) roll = seeds[3] & 0x7fffff;
        for (int i = first ? 7 : 4; i > 0 && v < count; --i) {
            roll = (roll << 1 | ((roll >> 22 ^ roll >> 4) & 1)) & 0x7fffff;
            silent[static_cast<std::size_t>(v++)] = (roll >> 15 & 1) != 0;
        }
    }
    return silent;
}

} // namespace

bool unpack_strip(std::span<const std::byte> packet, Part &part)
{
    Memory memory;
    if (!run_orders(packet, memory)) return false;
    const int count = static_cast<int>(memory.rows[0][0] & 0xff), loops = static_cast<int>(memory.rows[0][1] & 0xff);
    if (count < 3 || count > kMostVertices || loops > 11) return false;

    // positions and normals lie four vertices together: a row of x, a row of y, a row of z; two uvs a row, the second one turned about
    part.vertices.resize(static_cast<std::size_t>(count));
    for (std::size_t v = 0; v < part.vertices.size(); ++v) {
        PartVertex &to = part.vertices[v];
        const std::size_t group = 3 * (v / 4), lane = v % 4;
        auto number = [&](std::size_t row, std::size_t field) { return std::bit_cast<float>(memory.rows[row][field]); };
        to.position = {number(kPositions + group, lane), number(kPositions + group + 1, lane), number(kPositions + group + 2, lane)};
        const std::size_t uv = kUvs + v / 2;
        to.uv = v % 2 ? core::Vec2{number(uv, 3), number(uv, 2)} : core::Vec2{number(uv, 0), number(uv, 1)};
        to.colour = static_cast<std::uint16_t>(memory.rows[kColours + v][0]);
        if (memory.has_normals) {
            auto small = [&](std::size_t axis) { return static_cast<float>(std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(memory.rows[kNormals + group + axis][lane] & 0xff))); };
            to.normal = core::normalize({small(0), small(1), small(2)});
        }
    }

    const auto silent = silent_vertices(memory.rows[kSeeds], loops, count);
    std::uint32_t start = 0;                            // the winding turns about at each vertex, counted from where the run began
    for (std::uint32_t v = 0; v < part.vertices.size(); ++v) {
        if (silent[v]) {
            if (v == 0 || !silent[v - 1]) start = v;
            continue;
        }
        if (v < 2) continue;
        const bool odd = (v - start) % 2 != 0;
        part.triangles.insert(part.triangles.end(), {v - 2, odd ? v : v - 1, odd ? v - 1 : v});
    }
    return true;
}

world::FacingCone facing_cone(std::int16_t x, std::int16_t y, std::int16_t z, std::uint16_t angle)
{
    const core::Vec3 unseen_from{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
    return {core::normalize(-unseen_from), static_cast<float>(angle) * (2 * core::kPi / 65536.0f)};
}

} // namespace disc
