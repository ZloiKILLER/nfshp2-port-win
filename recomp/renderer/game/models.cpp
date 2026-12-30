#include "game/models.h"

#include <algorithm>
#include <bit>
#include <map>
#include <memory>
#include <span>
#include <unordered_map>

#include "core/log.h"
#include "game/old_file.h"
#include "import/common/own_level.h"
#include "import/common/strip_packet.h"
#include "import/common/surface_rule.h"
#include "memwatch.h"
#include "mirror_glass.h"
#include "world/assets.h"

namespace game {
namespace {

constexpr float kHoles = 0.38f;
constexpr u32 kUnseen = 1800, kSweep = 120;             // frames
constexpr u32 kRetry = 60;                              // until what the card had no memory for is tried again
constexpr int kFirstSlot = static_cast<int>(world::TextureSlot::first_free), kSlots = world::kTextureSlotCount - kFirstSlot;
constexpr u32 kStripBytes = 64;
enum StripFlag : u32 { kGloss = 4, kRoad = 0x40, kLit = 0x80, kReflects = 0x100, kHidden = 0x400, kCone = 0x1000 };

u64 mixed(u64 h, u64 v)
{
    h = (h ^ v) * 0x9e3779b97f4a7c15u;
    return h ^ h >> 32;
}

u64 sum_of(u32 address, u32 bytes)
{
    const u8 *p = host(address);
    u64 a = 1, b = 2, c = 3, d = 4;
    u32 i = 0;
    for (; i + 32 <= bytes; i += 32) {
        u64 w[4];
        memcpy(w, p + i, 32);
        a = (std::rotl(a, 27) ^ w[0]) * 0x9e3779b97f4a7c15u, b = (std::rotl(b, 27) ^ w[1]) * 0x9e3779b97f4a7c15u;
        c = (std::rotl(c, 27) ^ w[2]) * 0x9e3779b97f4a7c15u, d = (std::rotl(d, 27) ^ w[3]) * 0x9e3779b97f4a7c15u;
    }
    u64 h = mixed(mixed(mixed(a, b), c), d);
    for (; i + 4 <= bytes; i += 4) h = mixed(h, LW(address + i));
    return h;
}

// A stretch of the game's memory whose changes are noticed: by the write watch where there is one, else by reading it once a frame.
class Watched {
public:
    u64 sum(u32 address, u32 bytes)
    {
        if (address == address_ && bytes == bytes_) {
            if (frame_ == g_frame_no) return sum_;
            if (on_watch_ && memwatch_sum(address, bytes) == stamp_) return frame_ = g_frame_no, sum_;
        }
        address_ = address, bytes_ = bytes, frame_ = g_frame_no;
        on_watch_ = bytes <= 1u << 20 && memwatch_watch_range(address, bytes);
        stamp_ = on_watch_ ? memwatch_sum(address, bytes) : 0;
        return sum_ = sum_of(address, bytes);
    }

private:
    u32 address_ = 0, bytes_ = 0, frame_ = ~0u;
    bool on_watch_ = false;
    u64 stamp_ = 0, sum_ = 0;
};

struct Made {                                           // one look of a solid's geometry
    std::unique_ptr<Shape> shape;
    u64 vertices = 0;                                   // the sum they were read at
    u32 vertex_count = 0;
    u64 triangles = 0;
};
struct Known {
    u32 name = 0, strips = 0, data = 0;
    Watched table, vertices;
    u64 looked_for_glass = 0;                           // at which vertices
    bool has_glass = false;
    std::map<u64, Made> looks;                          // by everything but the vertices' numbers
};
std::unordered_map<u32, Known> g_solids;

world::AssetLibrary g_fresh;                            // this frame's new models, and whose they are
std::vector<Shape *> g_fresh_shapes;
std::vector<std::unique_ptr<Shape>> g_dropped;          // given up in the frame that may still name them
struct Batch {
    world::LibraryId library;
    int shown = 0;
};
std::vector<Batch> g_batches;

world::SurfaceLight surface_light(u32 material, Showroom showroom)
{
    float f[19];
    read_floats(material + (showroom == Showroom::yes ? 32 : 112), f, 19);
    world::SurfaceLight l;                              // as import/common/light_materials.cpp reads the disc's
    l.shine_power = f[0] * f[2], l.shine_strength = f[1] * f[3];
    l.diffuse = {f[4], f[5], f[6]}, l.reflection_low = f[7];
    l.specular = {f[8], f[9], f[10]}, l.reflection_high = f[11];
    l.gloss_power = f[12] * f[14], l.gloss_strength = f[13] * f[15];
    l.gloss_low = f[16] / 128, l.gloss_high = f[17] / 128;
    l.vertex_colour_mix = f[18];
    return l;
}

u32 light_material_of(u32 solid, int index)
{
    const int count = static_cast<s16>(LH(solid + 174));
    const u32 table = LW(solid + 188), own = index >= 0 && index < count && table ? LW(table + static_cast<u32>(index) * 8 + 4) : 0;
    return own ? own : LW(var::DefaultLightMaterial);
}

disc::BlendWord blend_word(unsigned char bits)
{
    return bits == 0x44 ? disc::BlendWord::lerp : bits == 0x48 ? disc::BlendWord::add : bits == 0x42 ? disc::BlendWord::subtract : disc::BlendWord::opaque;
}

world::Material material_of(u32 solid, u32 info, int texture, u32 flags, int light, bool sky, bool holes, Showroom showroom)
{
    world::Material m;
    const PictureWords w = info ? picture_words(info) : PictureWords{};
    disc::SurfaceWords words;
    words.blend = info ? blend_word(w.blend) : disc::BlendWord::opaque;
    words.see_through = words.blend != disc::BlendWord::opaque;
    words.on_surface = w.layer > 0;
    words.lit = flags & kLit, words.road_shine = flags & kRoad, words.reflects = flags & kReflects;
    words.sky = sky;
    auto kind = disc::surface_class(words);
    if (!kind) {                                        // what the track's data never has: without the parts that do not go together
        words.road_shine = words.on_surface = false;
        if (words.blend == disc::BlendWord::add || words.blend == disc::BlendWord::subtract) words.lit = words.reflects = false;
        if (words.blend == disc::BlendWord::subtract) words.blend = disc::BlendWord::lerp;
        if (sky && words.blend == disc::BlendWord::add) words.blend = disc::BlendWord::lerp;
        if (sky) words.lit = words.reflects = false;
        kind = disc::surface_class(words);
    }
    m.kind = kind ? *kind : world::MaterialClass::solid;
    m.name = info ? reinterpret_cast<const char *>(host(info + 8)) : "plain";
    if (texture >= 0) m.slot = static_cast<world::TextureSlot>(kFirstSlot + std::min(texture, kSlots - 1));
    if (words.lit || words.reflects || words.road_shine) {
        const u32 at = light_material_of(solid, light);
        m.light = disc::light_of(at ? surface_light(at, showroom) : world::SurfaceLight{}, words);
    }
    m.light.reflects_evenly = words.reflects && showroom == Showroom::yes;
    m.gloss_in_alpha = (flags & kGloss) != 0 || w.gloss_in_alpha || m.kind == world::MaterialClass::road;
    m.writes_depth = sky ? words.blend == disc::BlendWord::opaque : w.writes_depth;        // what tells the sky from what lies over it
    m.sorted = w.sorted;
    m.order = w.order;
    m.layer = w.layer;
    if (info)
        if (const int scroll = LB(info + 121); scroll != 0)
            m.scroll = {{read_float(info + 124), read_float(info + 128)}, scroll == 2 ? read_float(info + 132) : 0.0f};
    if (holes && !m.gloss_in_alpha && !world::is_blended(m.kind) && !(sky && !m.writes_depth)) {
        m.alpha_cut = kHoles;
        if (m.kind == world::MaterialClass::solid) m.kind = world::MaterialClass::cutout;
    }
    return m;
}

core::Vec4 vertex_colour(u16 c, bool shade)
{
    const float one = shade ? 255.0f / 8.0f : 16.0f;
    auto part = [&](int shift) { return static_cast<float>(c >> shift & 31) / one; };
    return {part(0), part(5), part(10), (c & 0x8000) != 0 ? 1.0f : 0.0f};
}

// ---- the glass of a car's own mirrors ----

// Which mirror a strip is (recomp/runtime/mirror_glass.h: every car's, known by the strip's first vertex), null: none.
const MirrorGlass *glass_of(const disc::Part &part)
{
    if (part.vertices.empty()) return nullptr;
    const core::Vec3 p = part.vertices.front().position;
    for (const MirrorGlass &m : kMirrorGlass)
        if (static_cast<size_t>(m.n) == part.vertices.size() && std::bit_cast<std::uint32_t>(p.x) == m.first[0] && std::bit_cast<std::uint32_t>(p.y) == m.first[1] &&
            std::bit_cast<std::uint32_t>(p.z) == m.first[2])
            return &m;
    return nullptr;
}

// The mirror's picture is 14 / 3 as wide as tall. A glass shows a part of it as wide as its own shape makes that, the left mirror one on
// the left; the outer third of a side mirror is bent and shows more.
core::Vec2 place_on_glass(const MirrorGlass &m, core::Vec3 p)
{
    const float wide = std::min(m.half_w / m.half_h * (3.0f / 14.0f), 0.9f), side = static_cast<float>(m.side), reach = m.side ? 4.0f / 9.0f : 0.0f;
    const float lo = 0.02f + wide / 2 * (1 + (m.side < 0 ? reach : 0.0f)), hi = 0.98f - wide / 2 * (1 + (m.side > 0 ? reach : 0.0f));
    const float middle = std::min(std::max(0.5f + 0.25f * side, lo), std::max(lo, hi));
    const core::Vec3 r = p - core::Vec3{m.centre[0], m.centre[1], m.centre[2]};
    float across = core::dot(r, {m.across[0], m.across[1], m.across[2]}) / m.half_w;
    const float up = core::dot(r, {m.up[0], m.up[1], m.up[2]}) / m.half_h, outer = across * side - 1.0f / 3;
    if (outer > 0) across += side * outer * outer;
    return {middle + across * wide / 2, 0.5f - up * 0.47f};
}

// Its triangles in small ones, so that the bend shows.
void lay_glass(const MirrorGlass &m, const disc::Part &part, std::vector<world::Vertex> &vertices, std::vector<std::uint32_t> &triangles)
{
    constexpr int kParts = 5;
    for (size_t t = 0; t + 2 < part.triangles.size(); t += 3) {
        const disc::PartVertex &a = part.vertices[part.triangles[t]], &b = part.vertices[part.triangles[t + 1]], &c = part.vertices[part.triangles[t + 2]];
        const auto first = static_cast<std::uint32_t>(vertices.size());
        const auto at = [&](int row, int n) { return first + static_cast<std::uint32_t>(row * (row + 1) / 2 + n); };
        for (int row = 0; row <= kParts; ++row)
            for (int n = 0; n <= row; ++n) {
                const float down = static_cast<float>(row) / kParts, along = static_cast<float>(n) / kParts;
                const core::Vec3 p = a.position + (b.position - a.position) * (down - along) + (c.position - a.position) * along;
                vertices.push_back({p, a.normal, {1, 1, 1, 1}, place_on_glass(m, p)});
            }
        for (int row = 0; row < kParts; ++row)
            for (int n = 0; n <= row; ++n) {
                triangles.insert(triangles.end(), {at(row, n), at(row + 1, n), at(row + 1, n + 1)});
                if (n < row) triangles.insert(triangles.end(), {at(row, n), at(row + 1, n + 1), at(row, n + 1)});
            }
    }
}

struct Unpacked {
    std::vector<world::Vertex> vertices;
    std::vector<world::BoneWeight> bones;
    std::vector<std::vector<std::uint32_t>> triangles;  // by strip
    std::vector<std::pair<u32, u32>> ranges;            // by strip: its vertices
    std::vector<bool> glass;                            // by strip: a mirror's
};

// The strip's picture as the disc has it, however large the one shown is.
world::LevelRule levels_of(u32 solid, u32 strip)
{
    const int texture = static_cast<s8>(LB(strip)), pictures = static_cast<s16>(LH(solid + 172));
    const u32 info = texture >= 0 && texture < pictures ? LW(LW(solid + 184) + static_cast<u32>(texture) * 8 + 4) : 0;
    disc::PictureMeasure p;
    if (info) p = {static_cast<s16>(LH(info + 0x24)), static_cast<s16>(LH(info + 0x26)), static_cast<s16>(static_cast<u16>(LH(info + 0x72) << 4)) >> 4, static_cast<int>(LB(info + 0x71))};
    return disc::level_rule(read_float(strip + 0x38), static_cast<s16>(LH(strip + 0x34)), static_cast<u16>(LH(strip + 0x36)), p);
}

Unpacked unpack(u32 solid, const ShapeWish &wish)
{
    Unpacked out;
    const int strips = static_cast<s16>(LH(solid + 52));
    const u32 table = LW(solid + 176);
    for (int i = 0; i < strips; ++i) {
        const u32 strip = table + static_cast<u32>(i) * kStripBytes, data = LW(strip + 8), bytes = LH(strip + 0xc) * 16u, first = static_cast<u32>(out.vertices.size());
        const bool lit = LH(strip + 0xe) & ~wish.without & kLit;
        disc::Part part;
        std::vector<std::uint32_t> &triangles = out.triangles.emplace_back();
        if (data && disc::unpack_strip({reinterpret_cast<const std::byte *>(host(data)), bytes}, part)) {
            const MirrorGlass *glass = wish.mirrors ? glass_of(part) : nullptr;
            out.glass.push_back(glass != nullptr);
            if (glass) {
                lay_glass(*glass, part, out.vertices, triangles);
                part = {};
            }
            const world::LevelRule levels = part.vertices.empty() ? world::LevelRule{} : levels_of(solid, strip);
            for (const disc::PartVertex &v : part.vertices) {
                out.vertices.push_back({v.position, v.normal, vertex_colour(v.colour, lit), v.uv, levels});
                if (!wish.with_bones) continue;
                auto low = [](float f) { return static_cast<std::uint8_t>(std::bit_cast<std::uint32_t>(f) & 0xff); };
                const std::uint8_t second = low(v.position.z);      // import/car/drivers.cpp, bones_of
                out.bones.push_back({low(v.position.x), low(v.position.y), second == 1 ? 0.0f : 1.0f - static_cast<float>(second) / 256.0f});
            }
            for (const std::uint32_t t : part.triangles) triangles.push_back(first + t);
        }
        out.glass.resize(out.triangles.size());
        out.ranges.emplace_back(first, static_cast<u32>(out.vertices.size()));
    }
    return out;
}

bool has_glass(Known &known, u32 solid, u64 vertices)
{
    if (known.looked_for_glass != vertices) {
        known.looked_for_glass = vertices;
        const Unpacked u = unpack(solid, {.mirrors = true});
        known.has_glass = std::find(u.glass.begin(), u.glass.end(), true) != u.glass.end();
    }
    return known.has_glass;
}

u64 triangles_sum(const Unpacked &u)
{
    u64 h = u.vertices.size();
    for (const auto &strip : u.triangles)
        for (const std::uint32_t t : strip) h = mixed(h, t);
    return h;
}

void leave_batch(Shape &s)
{
    if (s.batch >= 0 && --g_batches[static_cast<size_t>(s.batch)].shown == 0) remove_later(g_batches[static_cast<size_t>(s.batch)].library);
    s.batch = -1;
}

void drop(std::unique_ptr<Shape> s)
{
    if (s->dynamic.valid()) engine().remove_dynamic_mesh(s->dynamic);
    leave_batch(*s);
    g_dropped.push_back(std::move(s));
}

Made make(u32 solid, const ShapeWish &wish, const Shown &look)
{
    Made made;
    made.shape = std::make_unique<Shape>();
    const Unpacked u = unpack(solid, wish);
    made.vertex_count = static_cast<u32>(u.vertices.size());
    made.triangles = triangles_sum(u);

    world::Mesh mesh;
    mesh.name = reinterpret_cast<const char *>(host(solid + 16));
    mesh.vertices = u.vertices;
    mesh.bones = u.bones;
    mesh.keeps_file_order = true;
    const int strips = static_cast<s16>(LH(solid + 52)), pictures = static_cast<s16>(LH(solid + 172));
    const u32 table = LW(solid + 176), names = LW(solid + 184);
    struct Group {
        world::MaterialId material;
        std::vector<int> strips;
    };
    std::map<u64, size_t> group_of;
    std::vector<Group> groups;
    for (int i = 0; i < strips; ++i) {
        const u32 strip = table + static_cast<u32>(i) * kStripBytes, flags = LH(strip + 0xe) & ~wish.without;
        if ((flags & kHidden) || u.triangles[static_cast<size_t>(i)].empty()) continue;
        const int texture = static_cast<s8>(LB(strip)), light = static_cast<s8>(LB(strip + 0x1f));
        const bool named = texture >= 0 && texture < pictures;
        const u32 info = named ? LW(names + static_cast<u32>(texture) * 8 + 4) : 0;
        const bool glass = u.glass[static_cast<size_t>(i)];
        if (const bool alpha = !glass && info && LB(info + 77); alpha ? !wish.see_through : !wish.plain) continue;
        const u64 key = glass ? ~0ull : static_cast<u64>(flags & (kGloss | kRoad | kLit | kReflects)) << 32 | static_cast<u64>(light & 0xff) << 16 | static_cast<u64>(texture & 0xffff);
        const auto [at, is_new] = group_of.try_emplace(key, groups.size());
        if (is_new) {
            const Picture *shown = named ? look[static_cast<size_t>(kFirstSlot + std::min(texture, kSlots - 1))] : nullptr;
            groups.push_back({world::MaterialId{static_cast<std::uint32_t>(g_fresh.materials.size())}, {}});
            if (glass) {
                world::Material m;
                m.name = "mirror", m.kind = world::MaterialClass::solid, m.slot = world::TextureSlot::mirror, m.writes_depth = true;
                g_fresh.materials.push_back(std::move(m));
            } else g_fresh.materials.push_back(material_of(solid, info, named ? texture : -1, flags, light, wish.sky, shown && shown->source->min_a <= 48, wish.showroom));
        }
        groups[at->second].strips.push_back(i);
    }
    std::stable_partition(groups.begin(), groups.end(), [](const Group &g) { return !world::is_blended(g_fresh[g.material].kind); });
    for (const Group &g : groups) {
        world::Submesh s;
        s.material = g.material;
        s.first_index = static_cast<std::uint32_t>(mesh.indices.size());
        u32 low = ~0u, high = 0;
        for (const int i : g.strips) {
            const auto [from, to] = u.ranges[static_cast<size_t>(i)];
            low = std::min(low, from), high = std::max(high, to);
            for (const std::uint32_t t : u.triangles[static_cast<size_t>(i)]) {
                mesh.indices.push_back(t);
                s.bounds.add(mesh.vertices[t].position);
            }
        }
        s.index_count = static_cast<std::uint32_t>(mesh.indices.size()) - s.first_index;
        s.first_vertex = low, s.vertex_count = high - low;
        if (g.strips.size() == 1)                       // one strip's own cone; those of many pieces round a body face everywhere
            if (const u32 strip = table + static_cast<u32>(g.strips.front()) * kStripBytes; LH(solid + 50) & LH(strip + 0xe) & kCone) {      // where the game goes by it
                auto part = [&](u32 at) { return static_cast<s16>(LH(strip + at)); };
                s.cone = disc::facing_cone(part(0x30), part(0x32), part(0x34), static_cast<u16>(LH(strip + 0x36)));
            }
        mesh.bounds.join(s.bounds);
        mesh.submeshes.push_back(s);
        made.shape->sees_through |= world::is_blended(g_fresh[g.material].kind);
    }
    if (mesh.submeshes.empty()) return made;

    Shape &shape = *made.shape;
    shape.low = mesh.bounds.low, shape.high = mesh.bounds.high;
    shape.on_bones = wish.with_bones;
    shape.mesh = world::MeshId{static_cast<std::uint32_t>(g_fresh.meshes.size())};
    shape.model = world::ModelId{static_cast<std::uint32_t>(g_fresh.models.size())};
    world::Model model;
    model.name = mesh.name;
    model.lods.push_back({shape.mesh, 0, false});       // the game has chosen which of its models it is
    model.bounds = mesh.bounds;
    auto far = [](float a, float b) { return std::max(std::abs(a), std::abs(b)); };
    model.radius = core::length({far(shape.low.x, shape.high.x), far(shape.low.y, shape.high.y), far(shape.low.z, shape.high.z)});
    g_fresh.meshes.push_back(std::move(mesh));
    g_fresh.models.push_back(std::move(model));
    g_fresh_shapes.push_back(&shape);
    return made;
}

struct Bend {                                           // a body whose vertices are to be sent again
    Shape *shape;
    std::vector<world::Vertex> vertices;
};
std::vector<Bend> g_bent;

void sweep()
{
    if (g_frame_no % kSweep) return;
    for (auto s = g_solids.begin(); s != g_solids.end();) {
        std::erase_if(s->second.looks, [](auto &l) {
            if (g_frame_no - l.second.shape->seen < kUnseen) return false;
            drop(std::move(l.second.shape));
            return true;
        });
        s = s->second.looks.empty() ? g_solids.erase(s) : std::next(s);
    }
}

} // namespace

Shape *shape_of(u32 solid, const ShapeWish &asked, Shown &look)
{
    ShapeWish wish = asked;
    const int strips = static_cast<s16>(LH(solid + 52));
    const u32 table = LW(solid + 176);
    if (strips <= 0 || !table) return nullptr;
    Known &known = g_solids[solid];
    known.name = LW(solid + 8), known.strips = table;

    // everything that makes another model of the same vertices: the strips' words, the pictures' kinds, the light materials
    u64 key = mixed(known.name, static_cast<u64>(wish.sky) | static_cast<u64>(wish.showroom == Showroom::yes) << 1 | static_cast<u64>(wish.with_bones) << 2 |
                                static_cast<u64>(wish.plain) << 3 | static_cast<u64>(wish.see_through) << 4 | static_cast<u64>(strips) << 8 | static_cast<u64>(wish.without) << 32 |
                                static_cast<u64>((LH(solid + 50) & kCone) != 0) << 48);
    key = mixed(key, known.table.sum(table, static_cast<u32>(strips) * kStripBytes));
    const int pictures = static_cast<s16>(LH(solid + 172)), lights = static_cast<s16>(LH(solid + 174));
    const u32 names = LW(solid + 184), light_table = LW(solid + 188);
    for (int i = 0; i < pictures; ++i) {
        const u32 info = LW(names + static_cast<u32>(i) * 8 + 4);
        const Picture *p = picture_of(info);
        if (i < kSlots) look[static_cast<size_t>(kFirstSlot + i)] = p;
        if (!info) continue;
        const PictureWords w = picture_words(info);
        key = mixed(key, static_cast<u64>(w.blend) | static_cast<u64>(w.gloss_in_alpha) << 8 | static_cast<u64>(w.sorted) << 9 | static_cast<u64>(w.writes_depth) << 10 |
                             static_cast<u64>(p && p->source->min_a <= 48) << 11 | static_cast<u64>(w.layer & 0xff) << 16 | static_cast<u64>(w.order & 0xff) << 24 |
                             static_cast<u64>(LB(info + 121)) << 32 | static_cast<u64>(static_cast<u32>(i)) << 40);
    }
    if (light_table)
        for (int i = 0; i < lights; ++i)
            if (const u32 at = LW(light_table + static_cast<u32>(i) * 8 + 4)) key = mixed(key, sum_of(at + (wish.showroom == Showroom::yes ? 32 : 112), 76));

    // from the first strip's vertices to the end of the last one's
    const u32 last = table + static_cast<u32>(strips - 1) * kStripBytes, first_data = LW(table + 8), end = LW(last + 8) + LH(last + 0xc) * 16u;
    const u64 vertices = first_data && end > first_data && end - first_data < 4u << 20 ? known.vertices.sum(first_data, end - first_data) : 0;

    wish.mirrors = wish.mirrors && has_glass(known, solid, vertices);
    if (wish.mirrors) key = mixed(key, 1);

    Made &made = known.looks[key];
    if (made.shape && made.shape->refused && g_frame_no - made.shape->refused >= kRetry) drop(std::move(made.shape));
    if (made.shape && (made.vertices != vertices || (made.shape->unbent && g_frame_no - made.shape->unbent >= kRetry))) {
        made.shape->unbent = 0;
        Unpacked u = unpack(solid, wish);
        if (u.vertices.size() != made.vertex_count || triangles_sum(u) != made.triangles || !made.shape->model.valid()) drop(std::move(made.shape));      // another model there
        else if (!u.vertices.empty()) g_bent.push_back({made.shape.get(), std::move(u.vertices)});
        made.vertices = vertices;
    }
    if (!made.shape) {
        made = make(solid, wish, look);
        made.vertices = vertices;
    }
    made.shape->seen = g_frame_no;
    return made.shape->model.valid() ? made.shape.get() : nullptr;
}

void models_flush(std::vector<Change> &changes)
{
    if (!g_fresh_shapes.empty()) {
        g_fresh.name = "models";
        const auto library = engine().add_library(g_fresh);
        if (!library) {
            core::log_error("models: {}", library.error());
            pictures_spare();
            for (Shape *s : g_fresh_shapes) s->refused = std::max(g_frame_no, 1u);
        } else {
            g_batches.push_back({*library, static_cast<int>(g_fresh_shapes.size())});
            for (Shape *s : g_fresh_shapes) s->library = *library, s->batch = static_cast<int>(g_batches.size()) - 1;
        }
        g_fresh_shapes.clear();
    }
    g_fresh = {};
    for (Bend &b : g_bent) {
        if (!b.shape->library.valid()) continue;
        if (!b.shape->dynamic.valid()) {
            const auto made = engine().add_dynamic_mesh(b.shape->library, b.shape->mesh);
            if (!made) {
                core::log_error("a bent body: {}", made.error());
                pictures_spare();
                b.shape->unbent = std::max(g_frame_no, 1u);
                continue;
            }
            b.shape->dynamic = *made;
        }
        changes.push_back([mesh = b.shape->dynamic, vertices = std::move(b.vertices)](render::Renderer &r) { r.update_dynamic_mesh(mesh, 0, vertices); });
    }
    g_bent.clear();
    g_dropped.clear();
    sweep();
}

} // namespace game
