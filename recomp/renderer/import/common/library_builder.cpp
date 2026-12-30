#include "import/common/library_builder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <iterator>
#include <mutex>

#include "core/big_block.h"
#include "import/common/own_level.h"
#include "import/common/surface_rule.h"

namespace disc {
namespace {

constexpr float kHoles = 0.38f;                         // the game leaves out pixels with 48 of 128 or less, 49 stays
constexpr std::size_t kMostNames = 12;                  // in one error
constexpr core::NameHash kStandIn = core::name_hash("DEFAULTTEXTURE");         // in GLOBAL/GLOBALB.BUN
constexpr core::NameHash kRoadShine = core::name_hash("SPECULARFALLOFF");      // in every track's own pack

// Red, green, blue of 5 bits: 16 leaves the picture as it is. Where the surface is lit the vertex colour is a shade instead: 31 is
// full light.
core::Vec4 vertex_colour(std::uint16_t c, bool shade)
{
    const float one = shade ? 255.0f / 8.0f : 16.0f;
    auto part = [&](int shift) { return static_cast<float>(c >> shift & 31) / one; };
    return {part(0), part(5), part(10), (c & 0x8000) != 0 ? 1.0f : 0.0f};
}

// One cone round the cones of several parts.
world::FacingCone joined(const std::vector<world::FacingCone> &cones)
{
    core::Vec3 sum;
    for (const world::FacingCone &c : cones) sum += c.axis;
    world::FacingCone all{core::normalize(sum), 0};
    if (core::length(sum) == 0.0f) return {};
    for (const world::FacingCone &c : cones) all.angle = std::max(all.angle, c.angle + std::acos(std::clamp(core::dot(all.axis, c.axis), -1.0f, 1.0f)));
    return all.can_cull() ? all : world::FacingCone{};
}

// The changing pictures that are something that flows; the others (lamps, signs, arrows) blink and are to.
constexpr std::string_view kFlowing[] = {"WATER", "WATERC", "LAPPING", "CREEKBED"};
constexpr float kStepsPerSecond = 60;                   // the world's
constexpr std::size_t kMostInBetween = std::size_t{64} << 20;            // bytes of one surface's; the disc's take 19 MB at most

int steps_a_picture(float per_second)                   // 1: not a whole number of them
{
    const float steps = kStepsPerSecond / per_second, whole = std::round(steps);
    return whole >= 1 && std::abs(steps - whole) < 1e-3f ? static_cast<int>(whole) : 1;
}

// A picture nobody can read: plain grey.
world::Texture blank(const PictureRecord &picture)
{
    world::Texture t;
    t.name = picture.name, t.hash = picture.hash;
    t.width = t.height = 4;
    t.rgba.assign(t.level_offset(1), 128);
    for (std::size_t i = 3; i < t.rgba.size(); i += 4) t.rgba[i] = 255;
    return t;
}

// Vertices that are equal to the last bit become one.
class Welder {
public:
    explicit Welder(std::vector<world::Vertex> &vertices, std::size_t from) : vertices_(vertices), from_(from), table_(64, kEmpty) {}

    std::uint32_t add(const world::Vertex &v)
    {
        if ((count_ + 1) * 2 > table_.size()) grow();
        const std::size_t slot = find(v);
        if (table_[slot] != kEmpty) return table_[slot];
        const std::uint32_t index = static_cast<std::uint32_t>(vertices_.size());
        vertices_.push_back(v);
        table_[slot] = index;
        ++count_;
        return index;
    }

private:
    static constexpr std::uint32_t kEmpty = 0xffffffffu;
    static constexpr std::size_t kWords = 14;
    static_assert(sizeof(world::Vertex) == kWords * sizeof(float));         // no filler between the numbers: they can be compared as bytes

    std::size_t find(const world::Vertex &v) const
    {
        std::array<std::uint32_t, kWords> words;
        std::memcpy(words.data(), &v, sizeof v);
        std::uint64_t h = 1469598103934665603u;
        for (std::uint32_t w : words) h = (h ^ w) * 1099511628211u, h ^= h >> 29;
        std::size_t slot = h & (table_.size() - 1);
        while (table_[slot] != kEmpty && std::memcmp(&vertices_[table_[slot]], &v, sizeof v) != 0) slot = (slot + 1) & (table_.size() - 1);
        return slot;
    }
    void grow()
    {
        table_.assign(table_.size() * 2, kEmpty);
        for (std::size_t i = from_; i < vertices_.size(); ++i) table_[find(vertices_[i])] = static_cast<std::uint32_t>(i);
    }

    std::vector<world::Vertex> &vertices_;
    std::size_t from_;
    std::vector<std::uint32_t> table_;
    std::size_t count_ = 0;
};

} // namespace

LibraryBuilder::LibraryBuilder(Loading &loading, std::string name) : loading_(loading) { library_.name = std::move(name); }

void LibraryBuilder::trouble(std::string what)
{
    if (stand_in_) return loading_.tell(library_.name + ": " + what);
    if (std::find(missing_.begin(), missing_.end(), what) == missing_.end()) missing_.push_back(std::move(what));
}

core::Result<bool> LibraryBuilder::add_pictures(std::string_view file)
{
    core::Result<TextureFile> read = read_texture_file(loading_, file);
    if (!read) return core::Error{read.error()};
    files_.push_back(std::make_unique<TextureFile>(std::move(*read)));
    return true;
}

core::Result<bool> LibraryBuilder::add_light_materials(std::string_view file)
{
    const auto bytes = loading_.file(file);
    if (!bytes) return core::Error{bytes.error()};
    core::Result<std::vector<LightMaterial>> list = read_light_materials(**bytes);
    if (!list) return core::Error{std::string(file) + ": " + list.error()};
    for (LightMaterial &m : *list) light_materials_.emplace(m.hash.value, std::move(m));
    return true;
}

LibraryBuilder::Picture LibraryBuilder::find(core::NameHash picture) const
{
    for (const auto &file : files_)
        if (const PictureRecord *record = file->find(picture)) return {file.get(), record, record};
    return {};
}

world::TextureId LibraryBuilder::add_texture(core::NameHash picture) { return add_texture(picture, nullptr); }

world::TextureId LibraryBuilder::add_texture_of(std::string_view file, core::NameHash picture)
{
    core::Result<TextureFile> read = read_texture_file(loading_, file);
    if (!read) return {};
    const TextureFile &from = *other_files_.emplace_back(std::make_unique<TextureFile>(std::move(*read)));
    const PictureRecord *record = from.find(picture);
    if (!record) return {};
    const world::TextureId id{static_cast<std::uint32_t>(wanted_.size())};
    wanted_.push_back({&from, record, record});
    world::Texture &t = library_.textures.emplace_back();
    t.name = record->name;
    t.hash = picture;
    return id;
}

world::TextureId LibraryBuilder::add_texture(core::NameHash picture, const PictureRecord *surface)
{
    Picture found = find(picture);
    if (!found.record) {
        trouble(std::format("picture {:08x}", picture.value));
        return {};
    }
    if (surface) found.surface = surface;
    const std::pair key{picture.value, found.surface->laid()};
    if (const auto known = textures_.find(key); known != textures_.end()) return known->second;
    const world::TextureId id{static_cast<std::uint32_t>(wanted_.size())};
    wanted_.push_back(found);
    world::Texture &t = library_.textures.emplace_back();
    t.name = found.record->name;
    t.hash = picture;
    textures_.emplace(key, id);
    return id;
}

const world::SurfaceLight &LibraryBuilder::surface_light(core::NameHash name)
{
    auto at = light_materials_.find((name.valid() ? name : kDefaultLightMaterial).value);
    if (at == light_materials_.end()) {
        trouble(std::format("light material {:08x}", name.value));
        static const world::SurfaceLight plain;
        return plain;
    }
    return menu_ ? at->second.menu : at->second.race;
}

world::MaterialId LibraryBuilder::material_of(const Part &part, const MeshWish &wish)
{
    const world::TextureSlot slot = wish.slot_of ? wish.slot_of(part.picture) : world::TextureSlot::none;
    const bool uses_light = part.lit || part.reflects || part.road_shine;
    const unsigned how = unsigned{part.lit} | unsigned{part.road_shine} << 1 | unsigned{part.reflects} << 2 | unsigned{part.gloss} << 3 |
                         unsigned{wish.sky} << 4 | static_cast<unsigned>(slot) << 5;
    const MaterialKey key{part.picture.value, uses_light ? part.light_material.value : 0, how};
    const auto known = materials_.find(key);
    if (known != materials_.end()) return known->second;

    world::Material m;
    m.slot = slot;
    Picture found = find(part.picture);
    const bool replaced = stand_in_ && !found.record && part.picture.valid() && slot == world::TextureSlot::none;
    if (replaced) {
        found = find(kStandIn);
        if (std::find(stand_ins_.begin(), stand_ins_.end(), part.picture) == stand_ins_.end()) stand_ins_.push_back(part.picture);
    }
    static const PictureRecord none;
    const PictureRecord &p = found.record ? *found.record : none;
    if (found.record || (part.picture.valid() && slot == world::TextureSlot::none)) m.texture = add_texture(replaced ? kStandIn : part.picture);
    m.name = library_.name + "/" + (found.record ? p.name : std::format("{:08x}", part.picture.value));
    if (uses_light) m.light = light_of(surface_light(part.light_material), {.lit = part.lit, .road_shine = part.road_shine, .reflects = part.reflects});
    m.gloss_in_alpha = part.gloss;
    m.writes_depth = p.writes_depth;
    m.sorted = p.sorted;
    m.order = draw_order(p.order, p.sorted);
    m.layer = p.layer;
    m.scroll = p.scroll;
    if (found.file)
        for (const PictureChange &change : found.file->changes)
            if (!replaced) add_change(m, change, p);

    using enum world::MaterialClass;
    if (wish.sky) m.kind = sky;
    else if (p.blend == BlendWord::add) m.kind = blend_add;
    else if (p.blend == BlendWord::subtract) trouble("no shader for the subtracted picture " + p.name), m.kind = blend_lerp;
    else if (p.blend == BlendWord::lerp) m.kind = part.lit || part.reflects ? glass : p.layer > 0 ? decal : blend_lerp;
    else if (part.reflects) m.kind = paint;
    else if (part.lit) m.kind = lit;
    else if (part.road_shine) m.kind = road;
    else m.kind = solid;                                // or cutout: finish() looks at the pixels
    if (rule_) apply_surface_rule(m, p, part, wish.sky);
    const world::MaterialId id{static_cast<std::uint32_t>(library_.materials.size())};
    library_.materials.push_back(std::move(m));
    materials_.emplace(key, id);
    return id;
}

// A surface may wear any of the pictures that go round: it starts from its own. Four lamps with one each are a running light.
void LibraryBuilder::add_change(world::Material &m, const PictureChange &change, const PictureRecord &own)
{
    const auto first = std::find(change.pictures.begin(), change.pictures.end(), own.hash);
    if (first == change.pictures.end() || change.per_second <= 0) return;
    std::vector<core::NameHash> round = change.pictures;
    std::rotate(round.begin(), round.begin() + (first - change.pictures.begin()), round.end());
    m.pictures.clear();
    for (const core::NameHash picture : round) m.pictures.push_back(add_texture(picture, &own));
    m.pictures_per_second = change.per_second;
    m.pictures_in_real_time = change.in_real_time;
    if (std::find(std::begin(kFlowing), std::end(kFlowing), change.name) != std::end(kFlowing)) m.in_between = steps_a_picture(change.per_second);
}

void LibraryBuilder::apply_surface_rule(world::Material &m, const PictureRecord &p, const Part &part, bool sky)
{
    if (!p.unknown.empty()) trouble(std::format("picture {}: unknown {}", p.name, p.unknown));
    const core::Result<world::MaterialClass> kind = surface_class({p.blend, p.see_through, p.layer > 0, part.lit, part.road_shine, part.reflects, sky});
    if (!kind) return trouble(m.name + ": " + kind.error());
    m.kind = *kind;
    if (sky) m.writes_depth = p.blend == BlendWord::opaque;             // what tells the sky from what lies over it
    m.gloss_in_alpha = part.gloss || p.gloss_in_alpha || part.road_shine;
    if (part.road_shine) m.shine_texture = add_texture(kRoadShine);
}

world::LevelRule LibraryBuilder::levels_of(const Part &part) const
{
    const PictureRecord *p = picture_record(part.picture);
    return level_rule(part.density, part.facing_z, part.facing_angle, p ? PictureMeasure{p->width, p->height, p->level_words, p->steepness} : PictureMeasure{});
}

world::MeshId LibraryBuilder::add_mesh(const Solid &solid, const MeshWish &wish)
{
    world::Mesh mesh;
    mesh.name = solid.name;
    mesh.hash = solid.hash;
    mesh.pivot = solid.pivot;
    mesh.keeps_file_order = wish.keep_file_order;

    struct Group {                                      // the parts of one material become one submesh
        world::MaterialId material;
        std::vector<const Part *> parts;
        std::vector<std::uint32_t> first_vertices;      // by part, in file order only
    };
    std::vector<Group> groups;
    for (const Part &part : solid.parts) {
        const bool wanted = wish.wants ? wish.wants(part) : !part.hidden;
        const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
        if (wish.keep_file_order)                       // those of parts left out too: they are counted
            for (const PartVertex &v : part.vertices) mesh.vertices.push_back({v.position, v.normal, vertex_colour(v.colour, part.lit), v.uv, levels_of(part)});
        if (!wanted) continue;
        const world::MaterialId material = material_of(part, wish);
        auto group = std::find_if(groups.begin(), groups.end(), [&](const Group &g) { return g.material == material; });
        if (group == groups.end()) group = groups.insert(groups.end(), Group{material, {}, {}});
        group->parts.push_back(&part);
        group->first_vertices.push_back(first);
    }
    std::stable_partition(groups.begin(), groups.end(), [&](const Group &g) { return !world::is_blended(library_[g.material].kind); });

    for (const Group &group : groups) {
        world::Submesh submesh;
        submesh.material = group.material;
        submesh.first_index = static_cast<std::uint32_t>(mesh.indices.size());
        const std::size_t before = mesh.vertices.size();
        Welder welder(mesh.vertices, before);
        std::vector<world::FacingCone> cones;
        for (std::size_t n = 0; n < group.parts.size(); ++n) {
            const Part &part = *group.parts[n];
            const world::LevelRule levels = levels_of(part);
            std::vector<std::uint32_t> places;
            for (const PartVertex &v : part.vertices) {
                submesh.bounds.add(v.position);
                if (!wish.keep_file_order) places.push_back(welder.add({v.position, v.normal, vertex_colour(v.colour, part.lit), v.uv, levels}));
            }
            for (std::uint32_t i : part.triangles) mesh.indices.push_back(wish.keep_file_order ? group.first_vertices[n] + i : places[i]);
            cones.push_back(part.cone);
        }
        submesh.index_count = static_cast<std::uint32_t>(mesh.indices.size()) - submesh.first_index;
        if (submesh.index_count == 0) continue;
        const auto [low, high] = std::minmax_element(mesh.indices.begin() + submesh.first_index, mesh.indices.end());
        submesh.first_vertex = *low;
        submesh.vertex_count = *high - *low + 1;
        submesh.cone = joined(cones);
        mesh.bounds.join(submesh.bounds);
        mesh.submeshes.push_back(submesh);
    }
    const world::MeshId id{static_cast<std::uint32_t>(library_.meshes.size())};
    library_.meshes.push_back(std::move(mesh));
    return id;
}

world::ModelId LibraryBuilder::add_model(world::Model model)
{
    const world::ModelId id{static_cast<std::uint32_t>(library_.models.size())};
    library_.models.push_back(std::move(model));
    return id;
}

// By texture: one that any surface shows whatever its alpha counts as `none`, and so does one that no material names (a skin).
std::vector<AlphaUse> LibraryBuilder::uses_of_alpha() const
{
    std::vector<AlphaUse> uses(library_.textures.size(), AlphaUse::none);
    std::vector<bool> shown_whole(uses.size());
    for (const world::Material &m : library_.materials) {
        AlphaUse use = AlphaUse::none;
        if (!m.gloss_in_alpha && m.alpha_cut > 0) use = AlphaUse::holes;
        else if (!m.gloss_in_alpha && (world::is_blended(m.kind) || (m.kind == world::MaterialClass::sky && !m.writes_depth))) use = AlphaUse::see_through;
        auto note = [&](world::TextureId id, AlphaUse as) {
            if (!id.valid()) return;
            if (as == AlphaUse::none) shown_whole[id.index] = true;
            uses[id.index] = std::max(uses[id.index], as);
        };
        note(m.texture, use);
        for (const world::TextureId id : m.pictures) note(id, use);
        note(m.shine_texture, AlphaUse::none);
    }
    for (std::size_t i = 0; i < uses.size(); ++i)
        if (shown_whole[i]) uses[i] = AlphaUse::none;
    return uses;
}

core::Result<world::AssetLibrary> LibraryBuilder::finish()
{
    std::mutex lock;
    loading_.jobs().parallel_for(wanted_.size(), 4, [&](std::size_t from, std::size_t to) {
        const core::BigBlockOwner owner(core::BigBlock::picture_unpacked);
        for (std::size_t i = from; i < to; ++i) {
            core::Result<world::Texture> read = unpack_texture(*wanted_[i].file, *wanted_[i].record, loading_);
            world::Texture t = read ? std::move(*read) : blank(*wanted_[i].record);
            const PictureRecord &surface = *wanted_[i].surface;
            t.wrap_u = surface.repeats_u ? world::Wrap::repeat : world::Wrap::clamp;
            t.wrap_v = surface.repeats_v ? world::Wrap::repeat : world::Wrap::clamp;
            t.smooth = surface.smooth;
            t.smooth_when_small = surface.smooth_when_small;
            std::lock_guard hold(lock);
            library_.textures[i] = std::move(t);
            if (!read) trouble(read.error());
        }
    });
    if (!missing_.empty()) {
        std::sort(missing_.begin(), missing_.end());
        std::string text = std::format("{}: {} missing or broken:", library_.name, missing_.size());
        for (std::size_t i = 0; i < missing_.size() && i < kMostNames; ++i) text += (i ? "; " : " ") + missing_[i];
        return core::Error{text};
    }
    // whatever its record says: the game draws a road's shine with a filter of its own, smooth at any distance (EcstasyE.cpp, beside pTextureInfoSpecularFalloff)
    for (const world::Material &m : library_.materials)
        if (m.shine_texture.valid()) library_.textures[m.shine_texture.index].smooth_when_small = true;
    // holes: a picture not drawn with the see-through ones whose alpha falls low enough, and is no gloss map
    for (world::Material &m : library_.materials) {
        if (m.gloss_in_alpha || world::is_blended(m.kind) || !m.texture.valid() || m.kind == world::MaterialClass::road) continue;
        if (rule_ && m.kind == world::MaterialClass::sky && !m.writes_depth) continue;                 // blended over the sky before it
        const world::Texture &t = library_[m.texture];
        bool holes = false;
        for (std::size_t i = 3; i < t.level_bytes(0) && !holes; i += 4) holes = static_cast<float>(t.rgba[i]) < kHoles * 255;
        if (!holes) continue;
        m.alpha_cut = kHoles;
        if (m.kind == world::MaterialClass::solid) m.kind = world::MaterialClass::cutout;
    }
    const std::vector<AlphaUse> uses = uses_of_alpha();
    loading_.jobs().parallel_for(uses.size(), 4, [&](std::size_t from, std::size_t to) {
        const core::BigBlockOwner owner(core::BigBlock::picture_levels);
        for (std::size_t i = from; i < to; ++i) {
            world::Texture &t = library_.textures[i];
            if (t.replaced) complete_levels(t, levels_of_replacement(*wanted_[i].file, *wanted_[i].record, t.width), uses[i], kHoles);
            t.blend_levels = true;
            if (uses[i] != AlphaUse::none) fill_hidden_colours(t);
        }
    });
    add_pictures_between();
    return std::move(library_);
}

// The water's pictures follow each other 6 to 20 times a second, and each change is seen as a flicker. With the pictures in between it has
// a new one at every step of the world.
void LibraryBuilder::add_pictures_between()
{
    struct Mix {
        std::uint32_t from = 0, next = 0, to = 0;
        int part = 0, of = 1;
    };
    std::vector<Mix> mixes;
    std::map<std::tuple<std::uint32_t, std::uint32_t, int>, std::uint32_t> known;      // the first of a pair's: two surfaces may show one water
    std::uint32_t count = static_cast<std::uint32_t>(library_.textures.size());
    for (world::Material &m : library_.materials) {
        if (m.in_between < 2) continue;
        const auto unlike = [&](world::TextureId id) {
            const world::Texture &a = library_[m.pictures.front()], &b = library_[id];
            return a.width != b.width || a.height != b.height || a.levels != b.levels || a.rgba.size() != b.rgba.size();
        };
        if (std::any_of(m.pictures.begin(), m.pictures.end(), unlike)) {                // some of them replaced by larger ones
            m.in_between = 1;
            continue;
        }
        const std::size_t a_round = m.pictures.size() * library_[m.pictures.front()].rgba.size();
        const int wanted = m.in_between;                                                // fewer of large ones from data/replace, still evenly in time
        while (m.in_between > 1 && (wanted % m.in_between != 0 || a_round * static_cast<std::size_t>(m.in_between - 1) > kMostInBetween)) --m.in_between;
        std::vector<world::TextureId> all;
        for (std::size_t i = 0; i < m.pictures.size(); ++i) {
            const std::uint32_t from = m.pictures[i].index, next = m.pictures[(i + 1) % m.pictures.size()].index;
            const auto [at, fresh] = known.try_emplace({from, next, m.in_between}, count);
            all.push_back(m.pictures[i]);
            for (int part = 1; part < m.in_between; ++part) {
                const std::uint32_t to = at->second + static_cast<std::uint32_t>(part) - 1;
                all.push_back(world::TextureId{to});
                if (fresh) mixes.push_back({from, next, to, part, m.in_between}), ++count;
            }
        }
        m.pictures = std::move(all);
        m.pictures_per_second *= static_cast<float>(m.in_between);
    }
    library_.textures.resize(count);
    loading_.jobs().parallel_for(mixes.size(), 2, [&](std::size_t first, std::size_t last) {
        const core::BigBlockOwner owner(core::BigBlock::picture_levels);
        for (std::size_t i = first; i < last; ++i) library_.textures[mixes[i].to] = mixed(library_.textures[mixes[i].from], library_.textures[mixes[i].next], mixes[i].part, mixes[i].of);
    });
}

} // namespace disc
