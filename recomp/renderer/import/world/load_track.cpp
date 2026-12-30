// A track of the disc as one scene. Each kind of thing has its reader; here they are only called in order.
#include <algorithm>
#include <chrono>
#include <format>

#include "import/world/ambient_sounds.h"
#include "import/world/cameras.h"
#include "import/world/far_scenery.h"
#include "import/world/ground.h"
#include "import/world/lights.h"
#include "import/world/markers.h"
#include "import/world/scenery.h"
#include "import/world/sun.h"
#include "import/world/track_list.h"
#include "import/world/track_path.h"
#include "import/world/weather.h"

namespace disc {
namespace {

using Clock = std::chrono::steady_clock;

constexpr std::uint32_t kTrackRecord = 0x34200;
constexpr std::string_view kGlobal = "GLOBAL/GLOBALB.BUN", kInGame = "GLOBAL/INGAMEB.BUN", kMovingPictures = "GLOBAL/DYNTEX.tex";

double seconds_since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// Takes the value out of a result, or keeps its error. False: stop.
template <class T, class Into>
bool take(core::Result<T> &&result, Into &into, std::string &error)
{
    if (result) into = std::move(*result);
    else error = result.error();
    return error.empty();
}

// Something the track can do without: the log says what is wrong with it, and it stays empty.
template <class T, class Into>
void take_or_tell(core::Result<T> &&result, Into &into, Loading &loading, int track)
{
    if (result) into = std::move(*result);
    else loading.tell(std::format("track {}: {}; it is left out", track, result.error()));
}

void tell_unknown(const TrackReport &report, Loading &loading, int track)
{
    auto tell = [&](int count, const char *what) {
        if (count > 0) loading.tell(std::format("track {}: {} {}", track, count, what));
    };
    tell(report.unknown_scenery_bits, "things with unknown bits, which are not heeded");
    tell(report.unknown_ground_bits, "polygons of the ground with unknown bits, which are not heeded");
    tell(report.unknown_lights, "lights of an unknown kind, left out");
    tell(report.second_places, "things that stand in the world as they are, but are listed at two places: they are shown at the first");
}

// The track's own fog where no region reaches: the ground tone's, but none of it.
world::Fog fog_of_nowhere(const std::vector<world::WeatherRegion> &regions)
{
    for (const world::WeatherRegion &region : regions) {
        if (region.kind != world::WeatherKind::fog || region.radius != region.falloff_start) continue;
        world::Fog fog = region.fog;
        fog.amount = 0;
        return fog;
    }
    return {};
}

int zones_naming_no_section(const world::TrackScene &scene)
{
    int missing = 0;
    for (const world::Zone &zone : scene.zones)
        for (int number : zone.sections)
            missing += std::none_of(scene.sections.begin(), scene.sections.end(), [&](const world::Section &s) { return s.number == number; });
    return missing;
}

std::string convert(Loading &loading, std::span<const std::byte> bytes, LibraryBuilder &builder, world::TrackScene &scene, TrackReport &report)
{
    std::string error;
    ChunkIndex file;
    std::vector<Solid> solids, shared;
    std::vector<SceneryFileSection> sections;
    TrackPath path;
    if (!take(ChunkIndex::of(bytes), file, error) || !take(read_solids(bytes), solids, error)) return error;
    report.solids = static_cast<int>(solids.size());
    {
        const auto common = loading.file(kInGame);      // the shaking of bushes is there
        if (!common) return common.error();
        if (!take(read_solids(**common), shared, error)) return error;
    }
    if (const Chunk *record = file.first(kTrackRecord)) {
        Record r(record->body);
        scene.name = read_track_record(r, 0).name;
    }
    if (!take(read_scenery_sections(file, report), sections, error) || !take(read_zones(file), scene.zones, error)) return error;
    if (const core::Result<bool> placed = place_scenery(builder, sections, solids, shared, scene, report); !placed) return placed.error();
    report.zones_naming_no_section = zones_naming_no_section(scene);

    take_or_tell(read_sun(file, scene.number, builder), scene.sun, loading, scene.number);
    take_or_tell(read_weather(file, report), scene.weather, loading, scene.number);
    scene.fog = fog_of_nowhere(scene.weather);
    if (!take(read_lights(file, report), scene.lights, error) || !take(read_flares(file), scene.flares, error)) return error;
    scene.glow_textures = {builder.add_texture(core::name_hash("HEADLIGHTFLAREINNER")), builder.add_texture(core::name_hash("HEADLIGHTFLAREOUTER")),
                           builder.add_texture(core::name_hash("HEADLIGHTGLOW"))};

    take_or_tell(read_ground(file, report), scene.ground, loading, scene.number);
    take_or_tell(TrackPath::read(file), path, loading, scene.number);
    const GroundHeight height(scene.ground);
    scene.markers = read_markers(file, height, report);
    take_or_tell(start_grid(scene.markers, scene.direction, path, height, report), scene.start_grid, loading, scene.number);
    take_or_tell(read_cameras(file, height), scene.cameras, loading, scene.number);
    take_or_tell(read_soundscape(file, scene.number), scene.sounds, loading, scene.number);
    tell_unknown(report, loading, scene.number);
    return error;
}

} // namespace

core::Result<world::TrackScene> convert_track(Loading &loading, int number, world::Direction direction, TrackReport &report)
{
    const Clock::time_point start = Clock::now();
    const std::string track = std::format("track {}", number), models = std::format("TRACKS/TRACKB{}.BUN", number);
    const std::string pictures = std::format("TRACKS/TEX{}TRACK.tex", number), sky_pictures = std::format("TRACKS/TEX{}LOCATION.tex", number);

    world::TrackScene scene;
    scene.number = number;
    scene.direction = direction;
    {
        LibraryBuilder builder(loading, track);
        builder.use_surface_rule(true);
        builder.use_stand_ins(true);
        for (std::string_view file : {std::string_view(pictures), std::string_view(sky_pictures), kMovingPictures, kInGame, kGlobal})
            if (const core::Result<bool> added = builder.add_pictures(file); !added) return core::Error{track + ": " + added.error()};
        if (const core::Result<bool> added = builder.add_light_materials(kGlobal); !added) return core::Error{track + ": " + added.error()};
        {
            const auto bytes = loading.file(models);
            if (!bytes) return core::Error{track + ": " + bytes.error()};
            if (const std::string error = convert(loading, **bytes, builder, scene, report); !error.empty()) return core::Error{track + ": " + error};
        }
        loading.drop(models);
        for (core::NameHash picture : builder.stand_ins()) report.missing_pictures.push_back(std::format("{:08x}", picture.value));
        report.seconds_models = seconds_since(start);
        core::Result<world::AssetLibrary> library = builder.finish();
        if (!library) return core::Error{library.error()};
        scene.assets = std::move(*library);
    }
    loading.drop(pictures);
    loading.drop(sky_pictures);
    for (const world::Material &m : scene.assets.materials) report.reflecting_unlit += m.kind == world::MaterialClass::paint || m.kind == world::MaterialClass::glass;
    report.seconds_pictures = seconds_since(start) - report.seconds_models;
    for (const FarThing f : far_things(scene)) scene.only_for_zones.push_back(f != FarThing::shown);
    report.doubles = order_double_surfaces(scene, loading.jobs());
    report.seconds = seconds_since(start);
    return scene;
}

core::Result<world::TrackScene> load_track(Loading &loading, int number, world::Direction direction)
{
    TrackReport report;
    return convert_track(loading, number, direction, report);
}

} // namespace disc
