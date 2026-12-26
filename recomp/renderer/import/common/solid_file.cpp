#include "import/common/solid_file.h"

#include <algorithm>
#include <format>

#include "import/common/strip_packet.h"

namespace disc {
namespace {

constexpr std::uint32_t kSolidList = 0x80034000, kSolid = 0x80034002;
constexpr std::uint32_t kHeader = 0x34003, kParts = 0x34004, kPartData = 0x34005, kPictures = 0x34006, kBones = 0x34007, kMotion = 0x34012, kLightMaterials = 0x3401d;
constexpr std::size_t kPartBytes = 64;
constexpr float kStepsPerSecond = 60;

struct SolidChunks {
    std::span<const std::byte> header, parts, data, pictures, light_materials, motion;
    bool has_bones = false;
};

SolidChunks chunks_of(const Chunk &solid, bool &good)
{
    SolidChunks c;
    good = each_chunk(solid, [&](const Chunk &chunk) {
        switch (chunk.id) {
        case kHeader: c.header = chunk.aligned(16); break;
        case kParts: c.parts = chunk.aligned(16); break;
        case kPartData: c.data = chunk.aligned(16); break;
        case kPictures: c.pictures = chunk.body; break;
        case kLightMaterials: c.light_materials = chunk.aligned(16); break;
        case kMotion: c.motion = chunk.aligned(16); break;
        case kBones: c.has_bones = true; break;
        default: break;
        }
    });
    return c;
}

// The motion's frames: 48 bytes of header, then a matrix a frame. Each is shown for so many steps of the world.
world::RigidMotion read_motion(std::span<const std::byte> bytes)
{
    world::RigidMotion m;
    if (bytes.size() < 48) return m;
    Record r(bytes);
    const int frames = r.s16(0), steps = r.s8(3);
    m.waits_for_trigger = r.s8(2) != 0;
    m.frames_per_second = steps > 0 ? kStepsPerSecond / static_cast<float>(steps) : 0;
    for (int i = 0; i < frames; ++i) m.frames.push_back(r.matrix(48 + static_cast<std::size_t>(i) * 64));
    if (!r.good()) m.frames.clear();
    if (m.frames.size() > 2) {
        const core::Affine &a = m.frames.front(), &b = m.frames.back();
        const float apart = std::max({core::length(a.x - b.x), core::length(a.y - b.y), core::length(a.z - b.z), core::length(a.origin - b.origin)});
        m.ends_as_it_begins = apart < 1e-3f;
    }
    return m;
}

bool read_part(Record r, const SolidChunks &c, Part &part)
{
    Record pictures(c.pictures), light_materials(c.light_materials);
    const int picture = r.s8(0x00), light = r.s8(0x1f);
    if (picture >= 0) part.picture = pictures.hash(static_cast<std::size_t>(picture) * 8);
    if (light >= 0 && !c.light_materials.empty()) part.light_material = light_materials.hash(static_cast<std::size_t>(light) * 8);
    const std::uint16_t flags = r.u16(0x0e);
    part.lit = (flags & 0x80) != 0;
    part.road_shine = (flags & 0x40) != 0;
    part.reflects = (flags & 0x100) != 0;
    part.gloss = (flags & 4) != 0;
    part.hidden = (flags & 0x400) != 0;
    part.group = r.u8(0x1c);
    part.bounds = {r.vec3(0x10), r.vec3(0x20)};
    if (flags & 0x1000) part.cone = facing_cone(r.s16(0x30), r.s16(0x32), r.s16(0x34), r.u16(0x36));
    part.facing_z = r.s16(0x34);
    part.facing_angle = r.u16(0x36);
    part.density = r.f32(0x38);
    const std::size_t at = r.u32(0x08), size = std::size_t{r.u16(0x0c)} * 16;
    if (!r.good() || !pictures.good() || !light_materials.good() || at > c.data.size() || size > c.data.size() - at) return false;
    return unpack_strip(c.data.subspan(at, size), part);
}

core::Result<Solid> read_solid(const Chunk &chunk)
{
    bool good = true;
    const SolidChunks c = chunks_of(chunk, good);
    Record h(c.header);
    Solid s;
    s.hash = h.hash(0x08);
    s.name = h.text(0x10, 24);
    s.motion_of = h.hash(0x28);
    const unsigned flags = h.u16(0x30);
    s.flip_book_page = (flags & 0x10) != 0;
    s.starts_anywhere = (flags & 0x20) != 0;
    const int parts = h.s16(0x34);
    s.vertex_count = h.s16(0x38);
    s.original_vertex_count = h.s16(0x3a);
    s.bounds = {h.vec3(0x40), h.vec3(0x50)};
    s.pivot = h.matrix(0x60);
    s.on_bones = c.has_bones;
    if (!good || !h.good() || parts < 0) return core::Error{"solid " + s.name + ": a broken header"};
    if (!c.motion.empty()) s.motion = read_motion(c.motion);
    s.parts.resize(static_cast<std::size_t>(parts));
    for (std::size_t i = 0; i < s.parts.size(); ++i) {
        const std::size_t at = i * kPartBytes;
        if (at + kPartBytes > c.parts.size() || !read_part(Record(c.parts.subspan(at, kPartBytes)), c, s.parts[i]))
            return core::Error{std::format("solid {}: part {} cannot be read", s.name, i)};
    }
    return s;
}

} // namespace

core::Result<std::vector<Solid>> read_solids(std::span<const std::byte> file)
{
    std::vector<Solid> solids;
    std::string error;
    const bool whole = each_chunk(file, [&](const Chunk &list) {
        if (list.id != kSolidList) return;
        const bool good = each_chunk(list, [&](const Chunk &chunk) {
            if (chunk.id != kSolid || !error.empty()) return;
            core::Result<Solid> solid = read_solid(chunk);
            if (solid) solids.push_back(std::move(*solid));
            else error = solid.error();
        });
        if (!good && error.empty()) error = "a broken list of solids";
    });
    if (error.empty() && !whole) error = "a file cut short";
    if (!error.empty()) return core::Error{error};
    return solids;
}

} // namespace disc
