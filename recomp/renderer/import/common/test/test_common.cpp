// Reads what the disc has and compares with counts found by other readers of the same files.
#include <algorithm>
#include <chrono>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <set>

#include "core/image.h"
#include "core/testing.h"
#include "import/common/library_builder.h"
#include "import/common/light_source.h"
#include "import/common/own_level.h"
#include "import/common/picture_levels.h"
#include "import/common/surface_rule.h"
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

// A smaller level of 128 by 64 with 16 colours that is said to lie in the order of picture memory, as in NFS HP2 Redrive, comes out no other.
void half_page_levels(disc::Loading &loading)
{
    auto file = disc::read_texture_file(loading, "TRACKS/TEX13LOCATION.tex");
    if (!CHECK(file.ok())) return;
    int checked = 0;
    for (disc::PictureRecord &p : file->pictures) {
        if (p.name != "T_DIRTRD01" && p.name != "T_DIRTRDEND") continue;
        const auto right = disc::unpack_texture(*file, p, loading);
        if (!CHECK(right.ok() && right->levels > 1 && right->level_width(1) == 128 && right->level_height(1) == 64 && !p.scattered[1])) continue;
        p.scattered[1] = true;
        const auto marked = disc::unpack_texture(*file, p, loading);
        CHECK(marked.ok() && marked->rgba == right->rgba);
        ++checked;
    }
    CHECK(checked == 2);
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

// A car's lamps shine when they are on, whatever the disc has left of the name's end; the wall of a lighthouse does not.
void what_shines()
{
    using enum world::LightSource;
    const auto of = [](std::string_view name) { return disc::light_source_of(name.substr(0, 23), core::name_hash(name)); };
    CHECK(of("F50_HEADLIGHT_ON") == car_lamp && of("CORVETTECOP_BRAKELIGHT_ON") == car_lamp && of("CORVETTECOP_HEADLIGHT_ON") == car_lamp && of("MURCIELAGO_BRAKELIGHT_ON") == car_lamp);
    CHECK(of("F50_HEADLIGHT") == none && of("CORVETTECOP_BRAKELIGHT_DAMAGE0") == none && of("CHALLENGE_BRAKELIGHT_LEFT") == none && of("LIGHTHOUSESIGN") == none);
    CHECK(of("SUNCENTER") == sun && of("SUNHALO") == none && of("HEADLIGHTFLAREINNER") == glare && of("XE_SPARKSA") == spark);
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

// Four times as large, as somebody's picture in data/replace may be: each texel a square of them.
world::Texture enlarged(const world::Texture &of)
{
    constexpr int kTimes = 4;
    world::Texture t = of;
    t.width = of.width * kTimes, t.height = of.height * kTimes, t.levels = 1;
    t.rgba.resize(t.level_offset(1));
    for (int y = 0; y < t.height; ++y)
        for (int x = 0; x < t.width; ++x)
            std::copy_n(of.rgba.begin() + (y / kTimes * of.width + x / kTimes) * 4, 4, t.rgba.begin() + (y * t.width + x) * 4);
    return t;
}

// Bushes, branches and fences are as thick far off as they are near: on the levels made here, and half way from one to the next. The smallest
// one made is the size of the disc's smallest.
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
            world::Texture large = enlarged(*picture);
            const double near_by = part_left(large, 0, kHoles);
            if (near_by < 0.02 || near_by > 0.98) continue;
            const std::vector<std::uint8_t> before = large.rgba;
            const auto start = std::chrono::steady_clock::now();
            disc::complete_levels(large, disc::levels_of_replacement(*file, p, large.width), disc::AlphaUse::holes, kHoles);
            seconds += seconds_since(start);
            CHECK(std::equal(before.begin(), before.end(), large.rgba.begin()) && large.rgba.size() == large.level_offset(large.levels));
            CHECK(large.level_width(large.levels - 1) == picture->level_width(picture->levels - 1) && large.level_height(large.levels - 1) == picture->level_height(picture->levels - 1));
            for (double level = 1; level <= large.levels - 1; level += 0.5) {
                const double far_off = part_left(large, level, kHoles) / near_by;
                ++looked_at, thinner += far_off < 0.75, thicker += far_off > 1.33;
                if (p.name == "TUMBLEWEED_128_02") CHECK(far_off > 0.9 && far_off < 1.1);
            }
        }
        loading.drop(name);
    }
    std::printf("pictures with holes: %d looks from afar, %d thinner than near by, %d thicker; their levels made in %.0f ms\n", looked_at, thinner, thicker, seconds * 1000);
    CHECK(looked_at > 0 && thinner * 50 <= looked_at && thicker * 50 <= looked_at);
}

// A game installed by version 0.12 or before has the disc's packed files as they were, NAME.LZC, where one of today has NAME.BUN.
void packed_files(core::JobPool &jobs)
{
    namespace fs = std::filesystem;
    const fs::path root = fs::path(TEST_OUTPUT) / "packed_files";
    fs::create_directories(root / "GLOBAL");
    const auto bytes = [](std::initializer_list<int> numbers) {
        core::Bytes b;
        for (int n : numbers) b.push_back(static_cast<std::byte>(n));
        return b;
    };
    // the mark, a version, how it is packed, the size unpacked and packed; then marks of 16 things, each a byte or a piece of what came before
    const auto packed = [&](int how, int plain, int whole, std::initializer_list<int> rest) {
        core::Bytes b = bytes({'C', 'O', 'M', 'P', 1, 16, how, 0, plain, 0, 0, 0, whole, 0, 0, 0});
        const core::Bytes more = bytes(rest);
        b.insert(b.end(), more.begin(), more.end());
        return b;
    };
    const auto put = [&](const char *name, const core::Bytes &b) { CHECK(core::write_file(root / "GLOBAL" / name, b)); };
    const core::Bytes plain = bytes({'a', 'b', 'c', 'a', 'b', 'c', 'a', 'b', 'c', 'a', 'b', 'c', '!'});
    const core::Bytes repeated = packed(0, 13, 24, {8, 0, 'a', 'b', 'c', 6, 3, '!'});
    put("OLD.LZC", repeated);
    put("STORED.LZC", packed(1, 3, 19, {'x', 'y', 'z'}));
    put("PLAIN.LZC", plain);                            // a disc built anew has plain files under these names
    put("BOTH.LZC", repeated), put("BOTH.BUN", bytes({'n', 'e', 'w'}));
    put("NAMED.BUN", repeated);                         // the game unpacks by the mark, not by the name
    put("BEFORE.LZC", packed(0, 13, 24, {8, 0, 'a', 'b', 'c', 6, 4, '!'}));             // from before the first byte
    put("SHORT.LZC", packed(0, 13, 24, {8, 0, 'a', 'b'}));
    put("LONG.LZC", packed(0, 12, 24, {8, 0, 'a', 'b', 'c', 6, 3, '!'}));               // more than it says
    put("LESS.LZC", packed(0, 14, 24, {8, 0, 'a', 'b', 'c', 6, 3, '!'}));
    {
        core::Bytes huge = repeated;
        huge[11] = std::byte{0x7f};                     // two thousand million bytes out of eight
        put("HUGE.LZC", huge);
    }
    put("HEAD.LZC", bytes({'C', 'O', 'M', 'P', 1}));

    const core::FileTree data(root);
    disc::Loading loading(data, jobs);
    const auto holds = [&](const char *name, const core::Bytes &wanted) {
        const auto file = loading.file(name);
        return file.ok() && **file == wanted;
    };
    CHECK(holds("GLOBAL/OLD.BUN", plain));
    CHECK(holds("GLOBAL/STORED.BUN", bytes({'x', 'y', 'z'})));
    CHECK(holds("GLOBAL/PLAIN.BUN", plain));
    CHECK(holds("GLOBAL/BOTH.BUN", bytes({'n', 'e', 'w'})));
    CHECK(holds("GLOBAL/NAMED.BUN", plain));
    for (const char *name : {"BEFORE", "SHORT", "LONG", "LESS", "HUGE", "HEAD"}) {
        const auto file = loading.file("GLOBAL/" + std::string(name) + ".BUN");
        CHECK(!file.ok() && file.error().starts_with("GLOBAL/" + std::string(name) + ".LZC: "));
    }
    const auto none = loading.file("GLOBAL/NONE.BUN");
    CHECK(!none.ok() && none.error() == "no file GLOBAL/NONE.BUN");
}

// The game's own sum for a strip (EcstasyE.cpp, ComputeK), but for how roughly it takes logarithms.
void test_level_rule()
{
    using world::LevelRule;
    constexpr disc::PictureMeasure picture{128, 256};
    const auto same = [](const LevelRule &r, float repeats, float steepness) { return std::abs(r.repeats - repeats) <= 1.0f / 16 && r.steepness == steepness; };
    CHECK(disc::level_rule(0, 0, 0, picture).repeats == LevelRule::kUnsaid && disc::level_rule(1, 0, 0, {}).repeats == LevelRule::kUnsaid);
    // facing any way: seen as large as it is
    CHECK(same(disc::level_rule(0.25f, 0, 0, picture), -1, 1));
    // flat ground: 0.8 of it is taken to be seen along the ground
    CHECK(same(disc::level_rule(0.25f, 16384, 0, picture), 0.5f * std::log2(0.25f / 0.2f), 1));
    CHECK(same(disc::level_rule(0.25f, 16384, 32768, picture), 0.5f * std::log2(0.25f / 0.52f), 1));
    CHECK(same(disc::level_rule(0.25f, 0, 0, {128, 256, -80}), -6, 1));
    // less than nothing goes round to a large number, and too much of it to a small one
    CHECK(disc::level_rule(0.00001f, 0, 0, picture).repeats == LevelRule::kSmallest);
    CHECK(same(disc::level_rule(4, 0, 0, {64, 64, 0, 1}), 2 * (1 + 6) - 6, 2));
    CHECK(same(disc::level_rule(16, 0, 0, {64, 64, 0, 1}), 2 * (2 + 6) - 16 - 6, 2));
}

// A surface without the word for it does not reflect, whatever its light material says; a road's shine keeps its own two numbers.
void test_light_of()
{
    world::SurfaceLight l;
    l.shine_strength = 2, l.gloss_low = 0.3f, l.gloss_high = 0.8f, l.reflection_low = 0.08f, l.reflection_high = 0.12f;
    const auto all = disc::light_of(l, {.lit = true, .reflects = true}), none = disc::light_of(l, {.lit = true}), road = disc::light_of(l, {.road_shine = true});
    CHECK(all == l);
    CHECK(none.reflection_low == 0 && none.reflection_high == 0 && none.gloss_low == 0 && none.gloss_high == 0 && none.shine_strength == 2);
    CHECK(road.reflection_low == 0 && road.reflection_high == 0 && road.gloss_low == 0.3f && road.gloss_high == 0.8f);
    CHECK(disc::light_of(l, {.reflects = true}).in_vertices && !none.in_vertices);
}

} // namespace

int main()
{
    test_level_rule();
    test_light_of();
    what_shines();
    const core::FileTree data(TEST_DATA);
    core::JobPool jobs(5);
    packed_files(jobs);
    disc::Loading loading(data, jobs);
    track_11(loading);
    cars(loading);
    half_page_levels(loading);
    pictures(loading);
    colours_of_roads(loading);
    thin_pictures(loading);
    const auto lights = loading.file("GLOBAL/GLOBALB.BUN");
    const auto materials = lights ? disc::read_light_materials(**lights) : core::Error{lights.error()};
    CHECK(materials.ok() && materials->size() == 49 && materials->front().hash == disc::kDefaultLightMaterial);
    return core::testing::failures("import_common");
}
