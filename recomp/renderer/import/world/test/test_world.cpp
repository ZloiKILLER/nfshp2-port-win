// Converts every track of the disc, both ways round, and looks at all that comes out.
#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <set>

#include "checks.h"
#include "core/testing.h"

namespace {

using Clock = std::chrono::steady_clock;

struct Totals {
    int tracks = 0, unknown = 0;
    double seconds = 0, slowest = 0;
    std::array<long long, world::kMaterialClassCount> materials{};
    std::set<std::string> missing_models, missing_pictures, copies;
    std::array<int, 5> far_things{};
    int doubles_seen_again = 0;
    Compared compared;
};

void print(const world::TrackScene &s, const disc::TrackReport &r)
{
    std::size_t vertices = 0, triangles = 0, texels = 0, changing = 0, sliding = 0, places = 0;
    for (const world::Mesh &m : s.assets.meshes) vertices += m.vertices.size(), triangles += m.indices.size() / 3;
    for (const world::Texture &t : s.assets.textures) texels += t.rgba.size() / 4;
    for (const world::Material &m : s.assets.materials) changing += !m.pictures.empty(), sliding += m.scroll.speed.x != 0 || m.scroll.speed.y != 0;
    for (const world::Zone &z : s.zones) places += z.sections.size();
    std::printf("%d %-22s %.2f s | %zu meshes %zu vertices %zu triangles | %zu pictures %.1f M texels | %zu materials (%zu change, %zu slide) | %zu models (%d move, %d flip books)\n", s.number,
                s.name.c_str(), r.seconds, s.assets.meshes.size(), vertices, triangles, s.assets.textures.size(), static_cast<double>(texels) / 1e6, s.assets.materials.size(), changing, sliding,
                s.assets.models.size(), r.moving, r.flip_books);
    std::printf("   %zu instances in %zu sections, %zu zones of %.1f sections | %zu ground triangles | %zu weather, %zu lights, %zu flares, %zu markers, %zu cameras, %zu sounds\n", s.instances.size(),
                s.sections.size(), s.zones.size(), static_cast<double>(places) / static_cast<double>(s.zones.size()), s.ground.size(), s.weather.size(), s.lights.size(), s.flares.size(),
                s.markers.size(), s.cameras.size(), s.sounds.reverbs.size() + s.sounds.loops.size() + s.sounds.one_shots.size());
    std::printf("   left out: %d of the other direction, %d under another of the same shape, %d without a model; %d raised in the reflection, %d listed again, %d of a zone's sections not there, %d reflecting unlit, %d markers off the ground\n", r.other_direction,
                r.under_another, r.without_model, r.raised_in_reflection, r.listed_again, r.zones_naming_no_section, r.reflecting_unlit,
                r.markers_off_ground);
    std::printf("   surfaces in one plane: %d raised, to %d; %d made by splitting; %.2f s\n", r.doubles.raised, r.doubles.highest, r.doubles.split, r.doubles.seconds);
}

void convert(const core::FileTree &data, core::JobPool &jobs, const disc::TrackInfo &track, world::Direction direction, Totals &totals)
{
    disc::Loading loading(data, jobs);
    std::vector<std::weak_ptr<const core::Bytes>> blocks;
    for (const char *name : {"TRACKS/TRACKB{}.BUN", "TRACKS/TEX{}TRACK.tex", "TRACKS/TEX{}LOCATION.tex"}) {
        const auto block = loading.file(std::vformat(name, std::make_format_args(track.number)));
        if (CHECK(block.ok())) blocks.push_back(*block);
    }
    disc::TrackReport report;
    const core::Result<world::TrackScene> scene = disc::convert_track(loading, track.number, direction, report);
    if (!CHECK(scene.ok())) {
        std::printf("%s\n", scene.error().c_str());
        ++totals.unknown;
        return;
    }
    if (!CHECK(loading.troubles().empty())) std::printf("%s\n", loading.troubles().front().c_str());
    for (const auto &block : blocks) CHECK(block.expired());             // nothing of the track's files is left in memory
    CHECK(scene->number == track.number && scene->direction == direction);
    check_closed(*scene);
    check_surroundings(*scene, report);
    check_flags(*scene);
    check_doubled_sign(*scene, report);
    check_own_size(*scene, report);
    check_doubles(*scene, report, jobs, totals.doubles_seen_again);
    compare_with_samples(*scene, totals.compared);
    if (direction == world::Direction::forward) {
        count_far_things(*scene, totals.far_things, totals.copies);
        print(*scene, report);
        ++totals.tracks;
        for (const world::Material &m : scene->assets.materials) ++totals.materials[static_cast<std::size_t>(m.kind)];
    }
    totals.seconds += report.seconds;
    totals.slowest = std::max(totals.slowest, report.seconds);
    totals.missing_models.insert(report.missing_models.begin(), report.missing_models.end());
    totals.missing_pictures.insert(report.missing_pictures.begin(), report.missing_pictures.end());
}

} // namespace

int main()
{
    const core::FileTree data(TEST_DATA);
    core::JobPool jobs(5);
    const std::vector<disc::TrackInfo> tracks = disc::list_tracks(data);
    CHECK(tracks.size() == 30 && tracks.front().number == 11 && tracks.back().number == 66 && tracks.front().name == "Coastal Parklands");

    Totals totals;
    for (const disc::TrackInfo &track : tracks)
        for (world::Direction direction : {world::Direction::forward, world::Direction::backward}) convert(data, jobs, track, direction, totals);
    CHECK(disc::Loading::running() == 0);

    constexpr std::array<const char *, world::kMaterialClassCount> kClasses{"solid", "cutout", "road", "lit", "paint", "glass", "blend_lerp", "blend_add", "decal", "sky"};
    std::printf("%d tracks, each both ways: %.2f s, the slowest %.2f s; %d with an unknown surface, picture or chunk\nmaterials:", totals.tracks, totals.seconds, totals.slowest, totals.unknown);
    for (std::size_t i = 0; i < kClasses.size(); ++i) std::printf(" %s %lld", kClasses[i], totals.materials[i]);
    std::printf("\nplaced but in no file: %zu models, %zu pictures (", totals.missing_models.size(), totals.missing_pictures.size());
    for (const std::string &p : totals.missing_pictures) std::printf("%s", p.c_str());
    std::printf(")\nequal to the second reader's: %d models of %d corners, %d pictures of %.1f M texels, both ways counted\n", totals.compared.models, totals.compared.vertices,
                totals.compared.pictures, static_cast<double>(totals.compared.texels) / 1e6);
    std::printf("far things: %d shown with the whole track, %d no zone lists, %d are elsewhere too, %d point for point, %d coarse copies of the ground; copies under another name: (", totals.far_things[0], totals.far_things[1],
                totals.far_things[2], totals.far_things[3], totals.far_things[4]);
    for (const std::string &name : totals.copies) std::printf("%s ", name.c_str());
    std::printf(")\n");
    CHECK(totals.copies.contains("MARTINSPEAK") && totals.far_things[0] > 700);
    std::printf("%d pairs of surfaces in one plane met by a second look\n", totals.doubles_seen_again);
    CHECK(totals.doubles_seen_again > 200);
    CHECK(totals.unknown == 0 && totals.compared.models > 900 && totals.compared.pictures > 400);

    check_order_of_doubles();
    check_surfaces(data, jobs);
    check_fog();
    check_replacement(data, jobs, std::string(TEST_OUTPUT) + "/own_data");
    return core::testing::failures("import_world");
}
