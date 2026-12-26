#include "import/world/scenery_file.h"

#include <cmath>
#include <format>

namespace disc {
namespace {

constexpr std::uint32_t kSection = 0x80034100, kHeader = 0x34101, kKinds = 0x34102, kPlaces = 0x34103, kTree = 0x34104, kZones = 0x34106, kKnockedOver = 0x34027;
constexpr std::size_t kKindBytes = 40, kPlaceBytes = 48, kBoxBytes = 24, kZoneBytes = 288, kKnockedOverBytes = 8;
constexpr std::size_t kBoxChildren = 5, kZoneSections = 64, kZoneCorners = 16;

core::Aabb whole_metre_box(Record &r, std::size_t at)
{
    auto corner = [&](std::size_t o) { return core::Vec3{static_cast<float>(r.s16(o)), static_cast<float>(r.s16(o + 2)), static_cast<float>(r.s16(o + 4))}; };
    return {corner(at), corner(at + 6)};
}

SceneryKind read_kind(Record &r, std::size_t at)
{
    SceneryKind kind;
    for (std::size_t i = 0; i < kind.lods.size(); ++i) kind.lods[i] = {r.hash(at + i * 4), r.s16(at + 12 + i * 2), r.s8(at + 32 + i) != 0};
    kind.radius = r.f32(at + 36);
    return kind;
}

SceneryPlace read_place(Record &r, std::size_t at)
{
    SceneryPlace place;
    place.box = whole_metre_box(r, at);
    place.kind = r.u16(at + 12);
    place.bits = r.u16(at + 14);
    auto axis = [&](std::size_t o) {
        constexpr float kOne = 16384.0f;
        return core::Vec3{static_cast<float>(r.s16(o)) / kOne, static_cast<float>(r.s16(o + 2)) / kOne, static_cast<float>(r.s16(o + 4)) / kOne};
    };
    place.pose = {axis(at + 28), axis(at + 34), axis(at + 40), r.vec3(at + 16)};
    if (place.bits & kInPlace) place.pose = core::translation(place.pose.origin);
    return place;
}

SceneryBox read_box(Record &r, std::size_t at)
{
    SceneryBox box;
    box.box = whole_metre_box(r, at);
    const int children = r.s16(at + 12);
    for (std::size_t i = 0; i < kBoxChildren && static_cast<int>(i) < children; ++i) {
        const int code = r.s16(at + 14 + i * 2);
        if (code < 0) box.boxes.push_back(static_cast<std::uint32_t>(-code));
        else box.places.push_back(static_cast<std::uint32_t>(code));
    }
    return box;
}

core::Result<SceneryFileSection> read_section(const Chunk &chunk, TrackReport &report)
{
    std::span<const std::byte> header, kinds, places, tree;
    const bool whole = each_chunk(chunk, [&](const Chunk &part) {
        if (part.id == kHeader) header = part.aligned(16);
        if (part.id == kKinds) kinds = part.body;
        if (part.id == kPlaces) places = part.aligned(16);
        if (part.id == kTree) tree = part.body;
    });
    SceneryFileSection section;
    Record h(header), k(kinds), p(places), t(tree);
    section.number = h.s32(8);
    auto broken = [&](const char *what) { return core::Error{std::format("scenery section {}: {}", section.number, what)}; };
    if (!whole || !h.good()) return broken("a broken chunk");
    for (std::size_t at = 0; at + kKindBytes <= kinds.size(); at += kKindBytes) section.kinds.push_back(read_kind(k, at));
    for (std::size_t at = 0; at + kPlaceBytes <= places.size(); at += kPlaceBytes) section.places.push_back(read_place(p, at));
    for (std::size_t at = 0; at + kBoxBytes <= tree.size(); at += kBoxBytes) section.tree.push_back(read_box(t, at));
    for (SceneryPlace &place : section.places) {
        if (place.kind >= section.kinds.size()) return broken("a thing of a kind that is not there");
        report.unknown_scenery_bits += (place.bits & ~kKnownSceneryBits) != 0;
        place.bits &= kKnownSceneryBits;
    }
    for (std::size_t i = 0; i < section.tree.size(); ++i) {
        for (std::uint32_t box : section.tree[i].boxes)
            if (box <= i || box >= section.tree.size()) return broken("its tree of boxes is broken");
        for (std::uint32_t place : section.tree[i].places)
            if (place >= section.places.size()) return broken("a box with a thing that is not there");
    }
    return section;
}

// Turned the same way, with axes of length 1, square to each other.
core::Affine without_stretch(const core::Affine &pose)
{
    const core::Vec3 x = core::normalize(pose.x), z = core::normalize(core::cross(x, pose.y));
    return {x, core::cross(z, x), z, pose.origin};
}

// The things a car can knock over have a list of their own. As a track loads, the game takes the stretch off each of them, for the body that
// takes its place at a touch has none. With the file's own size a sign was twice as large until a car came near (issue 121).
void take_stretch_off(const ChunkIndex &file, std::vector<SceneryFileSection> &sections, TrackReport &report)
{
    constexpr float kSeen = 0.02f;
    for (const Chunk &chunk : file.all(kKnockedOver)) {
        Record r(chunk.body);
        for (std::size_t at = 0; at + kKnockedOverBytes <= r.size(); at += kKnockedOverBytes) {
            const int number = r.s16(at + 4), thing = r.s16(at + 6);
            for (SceneryFileSection &section : sections) {
                if (section.number != number || thing < 0 || static_cast<std::size_t>(thing) >= section.places.size()) continue;
                core::Affine &pose = section.places[static_cast<std::size_t>(thing)].pose;
                bool stretched = false;
                for (const core::Vec3 axis : {pose.x, pose.y, pose.z}) stretched |= std::abs(core::length(axis) - 1) > kSeen;
                report.unstretched += stretched;
                pose = without_stretch(pose);
            }
        }
    }
}

} // namespace

core::Result<std::vector<SceneryFileSection>> read_scenery_sections(const ChunkIndex &file, TrackReport &report)
{
    std::vector<SceneryFileSection> sections;
    for (const Chunk &chunk : file.all(kSection)) {
        core::Result<SceneryFileSection> section = read_section(chunk, report);
        if (!section) return core::Error{section.error()};
        sections.push_back(std::move(*section));
    }
    if (sections.empty()) return core::Error{"no scenery sections"};
    take_stretch_off(file, sections, report);
    return sections;
}

core::Result<std::vector<world::Zone>> read_zones(const ChunkIndex &file)
{
    std::vector<world::Zone> zones;
    for (const Chunk &chunk : file.all(kZones)) {
        Record r(chunk.body);
        for (std::size_t at = 0; at + kZoneBytes <= r.size(); at += kZoneBytes) {
            world::Zone zone;
            zone.number = r.s32(at + 8);
            zone.center = {r.f32(at + 12), r.f32(at + 16)};
            const int sections = r.s32(at + 24), corners = r.s32(at + 156);
            if (sections < 0 || sections > static_cast<int>(kZoneSections) || corners < 3 || corners > static_cast<int>(kZoneCorners))
                return core::Error{std::format("zone {}: broken", zone.number)};
            for (std::size_t i = 0; i < static_cast<std::size_t>(sections); ++i) zone.sections.push_back(r.s16(at + 28 + i * 2));
            for (std::size_t i = 0; i < static_cast<std::size_t>(corners); ++i) zone.outline.push_back({r.f32(at + 160 + i * 8), r.f32(at + 164 + i * 8)});
            zones.push_back(std::move(zone));
        }
    }
    if (zones.empty()) return core::Error{"no zones"};
    return zones;
}

} // namespace disc
