#include "import/world/track_list.h"

#include <algorithm>
#include <array>
#include <format>

namespace disc {
namespace {

constexpr std::uint32_t kTrackList = 0x34201;
constexpr std::string_view kListFile = "GLOBAL/GLOBALB.BUN";
constexpr std::size_t kMostListBytes = 1 << 20;

// The body of a chunk not inside another, without reading the rest of the file: this one is large and the menu only wants the names.
core::Bytes chunk_of(core::FileReader &file, std::uint32_t id)
{
    std::array<std::byte, 8> head;
    for (std::size_t at = 0; at + head.size() <= file.size();) {
        if (file.read(at, head) != head.size()) break;
        Record r(head);
        const std::size_t size = r.u32(4);
        at += head.size();
        if (size > file.size() - at) break;
        if (r.u32(0) == id && size <= kMostListBytes) {
            core::Bytes body(size);
            body.resize(file.read(at, body));
            return body;
        }
        at += size;
    }
    return {};
}

} // namespace

TrackInfo read_track_record(Record &r, std::size_t at)
{
    TrackInfo info{r.u8(at + 65), r.text(at, 32)};
    // the names end in the number of the track they were first made for: "Coastal Parklands T11"
    const std::size_t end = info.name.rfind(" T");
    if (end != std::string::npos && end + 2 < info.name.size() && info.name.find_first_not_of("0123456789", end + 2) == std::string::npos) info.name.resize(end);
    return info;
}

std::vector<TrackInfo> list_tracks(const core::FileTree &data)
{
    std::vector<TrackInfo> tracks;
    const std::unique_ptr<core::FileReader> file = data.open(kListFile);
    if (!file) return tracks;
    const core::Bytes list = chunk_of(*file, kTrackList);
    Record r(list);
    for (std::size_t at = 0; at + kTrackRecordBytes <= r.size(); at += kTrackRecordBytes) {
        TrackInfo info = read_track_record(r, at);
        // the list names tracks that are on no part of the disc
        if (data.has(std::format("TRACKS/TRACKB{}.BUN", info.number)) && data.has(std::format("TRACKS/TEX{}TRACK.tex", info.number))) tracks.push_back(std::move(info));
    }
    std::sort(tracks.begin(), tracks.end(), [](const TrackInfo &a, const TrackInfo &b) { return a.number < b.number; });
    return tracks;
}

} // namespace disc
