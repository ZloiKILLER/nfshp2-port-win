// Reads what the disc has and compares with counts found by other readers of the same files.
#include <algorithm>
#include <chrono>
#include <array>
#include <atomic>
#include <cmath>
#include <set>

#include "core/image.h"
#include "core/testing.h"
#include "import/common/library_builder.h"
#include "import/common/picture_levels.h"
#include "import/common/test/facing.h"

namespace {

double seconds_since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }

struct Winding {
    int with = 0, against = 0;
    void add(const disc::Part &part)
    {
        for (std::size_t i = 0; i + 2 < part.triangles.size(); i += 3) {
            const disc::PartVertex &a = part.vertices[part.triangles[i]], &b = part.vertices[part.triangles[i + 1]], &c = part.vertices[part.triangles[i + 2]];
            const core::Vec3 n = core::cross(b.position - a.position, c.position - a.position), mean = a.normal + b.normal + c.normal;
            const float side = core::dot(n, mean);
            with += side > 0;
            against += side < 0;
        }
    }
};

// The names of the models the track's sections place. The file has more: leftovers whose pictures are on no part of the disc.
std::set<std::uint32_t> placed_models(std::span<const std::byte> file)
{
    std::set<std::uint32_t> names;
    disc::each_chunk(file, [&](const disc::Chunk &section) {
        if (section.id != 0x80034100) return;
        disc::each_chunk(section, [&](const disc::Chunk &chunk) {
            if (chunk.id != 0x34102) return;
            disc::Record r(chunk.body.size() % 40 ? chunk.aligned(16) : chunk.body);
            for (std::size_t at = 0; at + 40 <= r.size(); at += 40)
                for (std::size_t lod = 0; lod < 3; ++lod) names.insert(r.u32(at + lod * 4));
        });
    });
    return names;
}

void track_11(disc::Loading &loading)
{
    const auto start = std::chrono::steady_clock::now();
    const auto bytes = loading.file("TRACKS/TRACKB11.BUN");
    if (!CHECK(bytes.ok())) return;
    const auto solids = disc::read_solids(**bytes);
    if (!CHECK(solids.ok())) {
        std::printf("%s\n", solids.error().c_str());
        return;
    }
    std::size_t vertices = 0, triangles = 0, parts = 0, wrong_count = 0, outside = 0;
    Facing of_parts, of_submeshes;
    for (const disc::Solid &s : *solids) {
        std::size_t of_solid = 0;
        parts += s.parts.size();
        for (const disc::Part &p : s.parts) {
            of_solid += p.vertices.size();
            triangles += p.triangles.size() / 3;
            of_parts.add(p.cone, p.triangles.size(), [&](std::size_t i) { return p.vertices[p.triangles[i]].position; });
            for (const disc::PartVertex &v : p.vertices)
                outside += v.position.x < p.bounds.low.x - 0.01f || v.position.x > p.bounds.high.x + 0.01f || v.position.z < p.bounds.low.z - 0.01f || v.position.z > p.bounds.high.z + 0.01f;
        }
        vertices += of_solid;
        wrong_count += of_solid != static_cast<std::size_t>(s.vertex_count);
    }
    std::printf("track 11: %zu solids, %zu parts, %zu vertices, %zu triangles, %zu solids of another count, %zu vertices outside their part's box, %.3f s\n", solids->size(), parts, vertices,
                triangles, wrong_count, outside, seconds_since(start));
    CHECK(solids->size() == 1104 && vertices == 237119);

    const auto start_build = std::chrono::steady_clock::now();
    disc::LibraryBuilder builder(loading, "track 11");
    for (const char *file : {"TRACKS/TEX11TRACK.tex", "TRACKS/TEX11LOCATION.tex", "GLOBAL/DYNTEX.tex", "GLOBAL/INGAMEB.BUN", "GLOBAL/GLOBALB.BUN"}) CHECK(builder.add_pictures(file).ok());
    CHECK(builder.add_light_materials("GLOBAL/GLOBALB.BUN").ok());
    const std::set<std::uint32_t> placed = placed_models(**bytes);
    for (const disc::Solid &s : *solids)
        if (placed.contains(s.hash.value)) builder.add_mesh(s, {});
    const auto library = builder.finish();
    if (!CHECK(library.ok())) {
        std::printf("%s\n", library.error().c_str());
        return;
    }
    std::array<int, world::kMaterialClassCount> kinds{};
    std::size_t welded = 0, indices = 0, submeshes = 0, cones = 0;
    for (const world::Material &m : library->materials) ++kinds[static_cast<std::size_t>(m.kind)];
    for (const world::Mesh &m : library->meshes) {
        welded += m.vertices.size();
        indices += m.indices.size();
        submeshes += m.submeshes.size();
        for (const world::Submesh &s : m.submeshes) {
            cones += s.cone.can_cull();
            of_submeshes.add(s.cone, s.index_count, [&](std::size_t i) { return m.vertices[m.indices[s.first_index + i]].position; });
            CHECK(s.first_vertex + s.vertex_count <= m.vertices.size() && s.material.index < library->materials.size());
        }
    }
    std::printf("  library: %zu meshes, %zu textures, %zu materials (", library->meshes.size(), library->textures.size(), library->materials.size());
    for (int k : kinds) std::printf(" %d", k);
    std::printf(" ), %zu submeshes (%zu with a cone), %zu vertices, %zu triangles, %.3f s\n", submeshes, cones, welded, indices / 3, seconds_since(start_build));
    std::printf("  facing cones: %d of %d parts and %d of %d submeshes have a triangle that faces another way\n", of_parts.wrong, of_parts.cones, of_submeshes.wrong, of_submeshes.cones);
    CHECK(of_parts.cones > 100 && of_parts.wrong == 0 && of_submeshes.cones > 20 && of_submeshes.wrong == 0);
    // a look at 64 of them, side by side
    core::Image sheet{1024, 1024, std::vector<std::uint8_t>(1024 * 1024 * 4)};
    for (std::size_t n = 0; n < 64 && n < library->textures.size(); ++n) {
        const world::Texture &t = library->textures[n];
        for (std::size_t y = 0; y < 128 && y < static_cast<std::size_t>(t.height); ++y)
            for (std::size_t x = 0; x < 128 && x < static_cast<std::size_t>(t.width); ++x)
                for (std::size_t c = 0; c < 4; ++c)
                    sheet.rgba[((n / 8 * 128 + y) * 1024 + n % 8 * 128 + x) * 4 + c] = t.rgba[(y * static_cast<std::size_t>(t.width) + x) * 4 + c];
    }
    CHECK(core::write_png(std::string(TEST_OUTPUT) + "/track_pictures.png", sheet));
}

void cars(disc::Loading &loading)
{
    Winding winding;
    Facing facing;
    std::size_t solids = 0, wrong = 0, bones = 0;
    for (const std::string &file : loading.data().list("CARS", ".geo")) {
        const auto bytes = loading.file(file);
        const auto list = bytes ? disc::read_solids(**bytes) : core::Result<std::vector<disc::Solid>>(core::Error{bytes.error()});
        if (!CHECK(list.ok())) std::printf("%s: %s\n", file.c_str(), list.error().c_str());
        if (!list) continue;
        for (const disc::Solid &s : *list) {
            std::size_t vertices = 0;
            for (const disc::Part &p : s.parts) {
                vertices += p.vertices.size();
                winding.add(p);
                facing.add(p.cone, p.triangles.size(), [&](std::size_t i) { return p.vertices[p.triangles[i]].position; });
            }
            ++solids;
            bones += s.on_bones;
            wrong += vertices != static_cast<std::size_t>(s.vertex_count);
        }
    }
    std::printf("cars: %zu solids, %zu of another vertex count, %zu on bones; triangles wound as their normals %d, against %d\n", solids, wrong, bones, winding.with, winding.against);
    CHECK(solids > 500 && wrong == 0 && winding.against * 50 < winding.with);
    std::printf("  facing cones: %d of %d parts have a triangle that faces another way\n", facing.wrong, facing.cones);
    CHECK(facing.cones > 100 && facing.wrong == 0);
}

// Every picture of every file: its hash must be that of its name (shorter than the field), its pixels must unpack.
void pictures(disc::Loading &loading)
{
    std::vector<std::string> files;
    for (const char *ending : {".tex", ".bun"})
        for (const char *folder : {"CARS", "FRONTEND", "GLOBAL", "TRACKS"})
            for (std::string &f : loading.data().list(folder, ending))
                if (f.find("TRACKS/TEX") == std::string::npos || f.find("TEX11") != std::string::npos || f.find("TEX4") != std::string::npos) files.push_back(std::move(f));
    std::size_t count = 0, unpacked = 0, by_name = 0, changes = 0;
    for (const std::string &name : files) {
        const auto file = disc::read_texture_file(loading, name);
        if (!CHECK(file.ok())) std::printf("%s\n", file.error().c_str());
        if (!file) continue;
        count += file->pictures.size();
        changes += file->changes.size();
        std::atomic<std::size_t> good = 0;
        loading.jobs().parallel_for(file->pictures.size(), 8, [&](std::size_t from, std::size_t to) {
            for (std::size_t i = from; i < to; ++i) good += disc::unpack_texture(*file, file->pictures[i], loading).ok();
        });
        unpacked += good;
        for (const disc::PictureRecord &p : file->pictures) by_name += p.name.size() >= 23 || core::name_hash(p.name) == p.hash;
        loading.drop(name);
    }
    std::printf("pictures: %zu files, %zu pictures, %zu unpacked, %zu hashes fit their names, %zu that change\n", files.size(), count, unpacked, by_name, changes);
    CHECK(count > 0 && unpacked == count);
}

// What the game's pictures go through (game/pictures.cpp), told by their records alone: a road keeps its colours where it does not shine.
void colours_of_roads(disc::Loading &loading)
{
    constexpr float kHoles = 0.38f;
    using disc::AlphaUse, disc::use_of_alpha;
    CHECK(use_of_alpha(true, false, 0, kHoles) == AlphaUse::none && use_of_alpha(true, true, 0, kHoles) == AlphaUse::none);
    CHECK(use_of_alpha(false, false, 0.375f, kHoles) == AlphaUse::holes && use_of_alpha(false, false, 0.3828f, kHoles) == AlphaUse::none);
    CHECK(use_of_alpha(false, true, 1, kHoles) == AlphaUse::see_through);

    int roads = 0, dull = 0;
    for (const char *name : {"TRACKS/TEX23LOCATION.tex", "TRACKS/TEX43LOCATION.tex", "TRACKS/TEX63LOCATION.tex", "CARS/TEXTURES.tex"}) {
        const auto file = disc::read_texture_file(loading, name);
        if (!CHECK(file.ok())) continue;
        for (const disc::PictureRecord &p : file->pictures) {
            if (!p.gloss_in_alpha) continue;
            auto picture = disc::unpack_texture(*file, p, loading);
            if (!CHECK(picture.ok())) continue;
            const std::vector<std::uint8_t> before(picture->rgba.begin(), picture->rgba.begin() + static_cast<std::ptrdiff_t>(picture->level_bytes(0)));
            std::uint8_t least = 255;
            for (std::size_t i = 3; i < before.size(); i += 4) least = std::min(least, before[i]);
            const AlphaUse use = use_of_alpha(p.gloss_in_alpha, p.blend != disc::BlendWord::opaque, static_cast<float>(least) / 255, kHoles);
            disc::complete_levels(*picture, use, kHoles);
            if (use != AlphaUse::none) disc::fill_hidden_colours(*picture);
            ++roads;
            dull += least == 0;
            CHECK(std::equal(before.begin(), before.end(), picture->rgba.begin()));
        }
        loading.drop(name);
    }
    std::printf("pictures with a gloss map: %d, %d with places that do not shine at all\n", roads, dull);
    CHECK(dull > 0);
}

// How much of a picture is there on the screen where the card is at `level`, between two of them as a rule: smoothed as it does it, and cut.
double part_left(const world::Texture &t, double level, float cut)
{
    const auto alpha = [&](int l, double u, double v) {
        const int width = t.level_width(l), height = t.level_height(l);
        const std::uint8_t *const p = t.rgba.data() + t.level_offset(l) + 3;
        const auto at = [&](int x, int y) {
            x = t.wrap_u == world::Wrap::repeat ? (x + width) % width : std::clamp(x, 0, width - 1);
            y = t.wrap_v == world::Wrap::repeat ? (y + height) % height : std::clamp(y, 0, height - 1);
            return p[(y * width + x) * 4] / 255.0;
        };
        const double x = u * width - 0.5, y = v * height - 0.5, fx = x - std::floor(x), fy = y - std::floor(y);
        const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
        return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
    };
    constexpr int kLooks = 20000;
    const int first = static_cast<int>(level);
    const double toward = level - first;
    int left = 0;
    for (int i = 0; i < kLooks; ++i) {                  // evenly spread, in step with no picture's own pattern
        const double u = std::fmod(i * 0.7548776662466927, 1.0), v = std::fmod(i * 0.5698402909980532, 1.0);
        double a = alpha(first, u, v);
        if (toward > 0) a = a * (1 - toward) + alpha(first + 1, u, v) * toward;
        left += a >= double{cut};
    }
    return static_cast<double>(left) / kLooks;
}

// Bushes, branches and fences are as thick far off as they are near: on the levels made here, and half way from one to the next.
void thin_pictures(disc::Loading &loading)
{
    constexpr float kHoles = 0.38f;
    int looked_at = 0, thinner = 0, thicker = 0;
    double seconds = 0;
    for (const char *name : {"TRACKS/TEX11LOCATION.tex", "TRACKS/TEX21LOCATION.tex", "TRACKS/TEX31LOCATION.tex", "TRACKS/TEX41LOCATION.tex", "TRACKS/TEX61LOCATION.tex"}) {
        const auto file = disc::read_texture_file(loading, name);
        if (!CHECK(file.ok())) continue;
        for (const disc::PictureRecord &p : file->pictures) {
            if (p.gloss_in_alpha || p.blend != disc::BlendWord::opaque || !p.smooth) continue;
            auto picture = disc::unpack_texture(*file, p, loading);
            if (!CHECK(picture.ok())) continue;
            picture->wrap_u = p.repeats_u ? world::Wrap::repeat : world::Wrap::clamp;
            picture->wrap_v = p.repeats_v ? world::Wrap::repeat : world::Wrap::clamp;
            const double near_by = part_left(*picture, 0, kHoles);
            if (near_by < 0.02 || near_by > 0.98) continue;
            const int of_the_disc = picture->levels;
            const std::vector<std::uint8_t> before = picture->rgba;
            const auto start = std::chrono::steady_clock::now();
            disc::complete_levels(*picture, disc::AlphaUse::holes, kHoles);
            seconds += seconds_since(start);
            CHECK(std::equal(before.begin(), before.end(), picture->rgba.begin()));
            for (double level = of_the_disc; picture->level_width(static_cast<int>(level) + 1) * picture->level_height(static_cast<int>(level) + 1) >= 64; level += 0.5) {
                const double far_off = part_left(*picture, level, kHoles) / near_by;
                ++looked_at, thinner += far_off < 0.75, thicker += far_off > 1.33;
                if (p.name == "TUMBLEWEED_128_02") CHECK(far_off > 0.9 && far_off < 1.1);
            }
        }
        loading.drop(name);
    }
    std::printf("pictures with holes: %d looks from afar, %d thinner than near by, %d thicker; their levels made in %.0f ms\n", looked_at, thinner, thicker, seconds * 1000);
    CHECK(looked_at > 0 && thinner * 50 <= looked_at && thicker * 50 <= looked_at);
}

} // namespace

int main()
{
    const core::FileTree data(TEST_DATA);
    core::JobPool jobs(5);
    disc::Loading loading(data, jobs);
    track_11(loading);
    cars(loading);
    pictures(loading);
    colours_of_roads(loading);
    thin_pictures(loading);
    const auto lights = loading.file("GLOBAL/GLOBALB.BUN");
    const auto materials = lights ? disc::read_light_materials(**lights) : core::Error{lights.error()};
    CHECK(materials.ok() && materials->size() == 49 && materials->front().hash == disc::kDefaultLightMaterial);
    return core::testing::failures("import_common");
}
