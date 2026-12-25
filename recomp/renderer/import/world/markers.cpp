#include "import/world/markers.h"

#include <algorithm>
#include <array>
#include <format>

namespace disc {
namespace {

constexpr std::uint32_t kMarkers = 0x34146;
constexpr std::size_t kMarkerBytes = 24;
constexpr int kGridPlaces = 8;
constexpr std::string_view kForwardGrid = "ForwardStartingPosition", kBackwardGrid = "BackwardStartingPosition";
constexpr std::array<std::string_view, 9> kNames{kForwardGrid,         kBackwardGrid,        "ForwardStartLine",   "BackwardStartLine", "ForwardFinishLine",
                                                 "BackwardFinishLine", "SplitTimeBoundary1", "SplitTimeBoundary2", "SplitTimeBoundary3"};

} // namespace

std::vector<world::Marker> read_markers(const ChunkIndex &file, const GroundHeight &ground, TrackReport &report)
{
    std::vector<world::Marker> markers;
    for (const Chunk &chunk : file.all(kMarkers)) {
        Record r(chunk.body);
        for (std::size_t at = 0; at + kMarkerBytes <= r.size(); at += kMarkerBytes) {
            world::Marker marker;
            marker.hash = r.hash(at + 8);
            for (std::string_view name : kNames)
                if (core::name_hash(name) == marker.hash) marker.name = name;
            marker.param = r.s32(at + 12);
            const core::Vec2 place{r.f32(at + 16), r.f32(at + 20)};
            const std::optional<float> height = ground.highest(place);
            report.markers_off_ground += !height;
            marker.position = {place.x, place.y, height.value_or(0)};
            markers.push_back(std::move(marker));
        }
    }
    return markers;
}

core::Result<std::vector<world::StartPlace>> start_grid(const std::vector<world::Marker> &markers, world::Direction direction, const TrackPath &path, const GroundHeight &ground,
                                                        TrackReport &report)
{
    const core::NameHash name = core::name_hash(direction == world::Direction::forward ? kForwardGrid : kBackwardGrid);
    std::vector<world::StartPlace> grid;
    float height = 0;                                   // the place before's: how the game keeps to one of several layers
    for (int place = 0; place < kGridPlaces; ++place) {
        const auto marker = std::find_if(markers.begin(), markers.end(), [&](const world::Marker &m) { return m.hash == name && m.param == place; });
        if (marker == markers.end()) return core::Error{std::format("no place {} on the start grid", place)};
        const core::Vec2 at{marker->position.x, marker->position.y};
        const std::optional<float> z = ground.at(at, height);
        report.start_places_off_ground += !z;
        height = z.value_or(height);
        core::Vec2 ahead = path.ahead_at(at);
        if (direction == world::Direction::backward) ahead = ahead * -1.0f;
        grid.push_back({place, {{ahead.x, ahead.y, 0}, {-ahead.y, ahead.x, 0}, {0, 0, 1}, {at.x, at.y, height}}});
    }
    return grid;
}

} // namespace disc
