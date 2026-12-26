#include <algorithm>
#include <array>
#include <cmath>

#include "checks.h"
#include "core/bytes.h"
#include "core/deflate.h"
#include "core/testing.h"
#include "samples.h"

namespace {

template <class T>
void put(std::vector<std::byte> &into, const T &value)
{
    const std::size_t at = into.size();
    into.resize(at + sizeof value);
    core::write_at<T>(into, at, value);
}

using Corner = std::array<std::byte, 22>;               // position, uv, colour as the disc has it

Corner corner(const world::Vertex &v)
{
    auto five_bits = [](float c) { return static_cast<unsigned>(std::lround(c * 16)); };
    std::vector<std::byte> bytes;
    put(bytes, v.position);
    put(bytes, v.uv);
    put(bytes, static_cast<std::uint16_t>(five_bits(v.colour.x) | five_bits(v.colour.y) << 5 | five_bits(v.colour.z) << 10 | (v.colour.w > 0.5f ? 0x8000u : 0u)));
    Corner c{};
    if (bytes.size() == c.size()) std::copy(bytes.begin(), bytes.end(), c.begin());
    return c;
}

// The same for whatever order triangles come in and whichever corner they begin with; not for another winding.
std::uint32_t sum_of(const world::AssetLibrary &a, const world::Mesh &mesh)
{
    std::uint32_t sum = 0;
    for (const world::Submesh &s : mesh.submeshes)
        for (std::size_t i = s.first_index; i < std::size_t{s.first_index} + s.index_count; i += 3) {
            std::array<Corner, 3> corners;
            for (std::size_t k = 0; k < 3; ++k) corners[k] = corner(mesh.vertices[mesh.indices[i + k]]);
            std::rotate(corners.begin(), std::min_element(corners.begin(), corners.end()), corners.end());
            std::vector<std::byte> bytes;
            put(bytes, a[a[s.material].texture].hash.value);
            for (const Corner &c : corners) put(bytes, c);
            sum += core::crc32(bytes);
        }
    return sum;
}

// Of the disc's own levels. The colour of a texel with no alpha is never seen, and the import puts another there.
std::uint32_t sum_of(const world::Texture &t, int levels)
{
    std::vector<std::uint8_t> pixels(t.rgba.begin(), t.rgba.begin() + static_cast<std::ptrdiff_t>(t.level_offset(levels)));
    for (std::size_t i = 0; i < pixels.size(); i += 4)
        if (pixels[i + 3] == 0) pixels[i] = pixels[i + 1] = pixels[i + 2] = 0;
    return core::crc32(std::as_bytes(std::span(pixels)));
}

} // namespace

void compare_with_samples(const world::TrackScene &scene, Compared &compared)
{
    const bool forward = scene.direction == world::Direction::forward;
    std::uint32_t places = 0;
    int count = 0;
    auto add = [&](core::NameHash model, const core::Affine &place) {
        std::vector<std::byte> bytes;
        put(bytes, model.value);
        put(bytes, place);
        places += core::crc32(bytes);
        ++count;
    };
    for (const world::Instance &i : scene.instances) {
        add(scene.assets[i.model].hash, i.current);
        if (stands_over_another(scene, i)) add(core::NameHash{0x344d078c}, i.current);      // XS_BIGDONOTENTER_1_00: the second reader has both
    }
    for (const samples::Places &p : samples::kPlaces) {
        if (p.track != scene.number) continue;
        CHECK(count == (forward ? p.forward : p.backward));
        CHECK(places == (forward ? p.forward_sum : p.backward_sum));
    }
    for (const samples::Model &m : samples::kModels) {
        if (m.track != scene.number) continue;
        const world::MeshId id = world::find_mesh(scene.assets, {m.name});
        if (!CHECK(id.valid())) continue;
        const world::Mesh &mesh = scene.assets[id];
        const bool same = static_cast<int>(mesh.indices.size() / 3) == m.triangles && sum_of(scene.assets, mesh) == m.sum;
        if (!CHECK(same)) std::printf("  track %d, model %s\n", scene.number, mesh.name.c_str());
        ++compared.models;
        compared.vertices += static_cast<int>(mesh.indices.size());
    }
    for (const samples::Picture &p : samples::kPictures) {
        if (p.track != scene.number) continue;
        const world::TextureId id = world::find_texture(scene.assets, {p.name});
        if (!CHECK(id.valid())) continue;
        const world::Texture &t = scene.assets[id];
        const bool same = t.width == p.width && t.height == p.height && t.levels == p.levels && t.rgba.size() == t.level_offset(t.levels) && sum_of(t, p.levels) == p.sum;
        if (!CHECK(same)) std::printf("  track %d, picture %s, %d bits\n", scene.number, t.name.c_str(), p.bits);
        ++compared.pictures;
        compared.texels += t.level_offset(p.levels) / 4;
    }
    // Upright bars a texel wide on the disc's smallest level: on any smaller one there are none, and the fence of the promenade was posts alone.
    if (const world::TextureId id = world::find_texture(scene.assets, core::name_hash("WALL_RAIL")); scene.number / 10 == 6 && CHECK(id.valid())) {
        const world::Texture &t = scene.assets[id];
        CHECK(t.levels == 3 && t.level_width(2) == 8 && t.level_height(2) == 32);
    }
}
