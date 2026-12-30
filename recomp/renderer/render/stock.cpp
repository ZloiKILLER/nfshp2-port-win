#include "render/stock.h"

#include <algorithm>
#include <cmath>

#include "core/big_block.h"
#include "core/log.h"
#include "render/packed_vertex.h"

namespace render {
namespace {

using world::MaterialClass;

core::Error bad(const world::AssetLibrary &a, const std::string &what) { return core::Error{a.name + ": " + what}; }

// Every number in it points at something, so nothing after this has to look again.
core::Result<bool> check(const world::AssetLibrary &a)
{
    for (const world::Texture &t : a.textures) {
        if (t.width <= 0 || t.height <= 0 || t.levels <= 0) return bad(a, "texture " + t.name + " has no size");
        if (t.rgba.size() < t.level_offset(t.levels)) return bad(a, "texture " + t.name + " is shorter than its size");
    }
    auto texture_ok = [&](world::TextureId id) { return !id.valid() || id.index < a.textures.size(); };
    for (const world::Material &m : a.materials)
        if (!texture_ok(m.texture) || !texture_ok(m.shine_texture) || !std::all_of(m.pictures.begin(), m.pictures.end(), texture_ok))
            return bad(a, "material " + m.name + " has a texture that is not there");
    for (const world::Mesh &m : a.meshes) {
        if (m.vertices.size() > kVerticesOfAMesh) return bad(a, "mesh " + m.name + " has more vertices than a mesh may have");
        for (const world::Submesh &s : m.submeshes) {
            if (s.material.index >= a.materials.size()) return bad(a, "mesh " + m.name + " has no material");
            if (std::uint64_t{s.first_index} + s.index_count > m.indices.size()) return bad(a, "mesh " + m.name + " has a part past its indices");
        }
        for (const std::uint32_t i : m.indices)
            if (i >= m.vertices.size()) return bad(a, "mesh " + m.name + " has an index past its vertices");
        if (!m.bones.empty() && m.bones.size() != m.vertices.size()) return bad(a, "mesh " + m.name + " has bones for some vertices only");
    }
    for (const world::Model &m : a.models) {
        for (const world::ModelLod &l : m.lods)
            if (l.mesh.index >= a.meshes.size()) return bad(a, "model " + m.name + " has a mesh that is not there");
        for (const world::MeshId id : m.flip_book.meshes)
            if (id.index >= a.meshes.size()) return bad(a, "model " + m.name + " has a page that is not there");
    }
    return true;
}

bool same_but_for_places(const world::AssetLibrary &a, const world::FlipBook &book)
{
    if (book.meshes.size() < 2 || book.meshes_per_second <= 0) return false;
    const world::Mesh &first = a.meshes[book.meshes.front().index];
    return first.bones.empty() && std::all_of(book.meshes.begin() + 1, book.meshes.end(), [&](world::MeshId id) {
        const world::Mesh &m = a.meshes[id.index];
        return m.indices == first.indices && m.bones.empty() &&
               std::equal(m.vertices.begin(), m.vertices.end(), first.vertices.begin(), first.vertices.end(),
                          [](const world::Vertex &v, const world::Vertex &w) { return v.uv == w.uv && v.colour == w.colour; }) &&
               std::equal(m.submeshes.begin(), m.submeshes.end(), first.submeshes.begin(), first.submeshes.end(), [](const world::Submesh &s, const world::Submesh &t) {
                   return s.material == t.material && s.first_index == t.first_index && s.index_count == t.index_count;
               });
    });
}

Pipe pipe_of(const world::Material &m)
{
    const bool cut = m.alpha_cut > 0;
    switch (m.kind) {
    case MaterialClass::solid: return cut ? Pipe::solid_cut : Pipe::solid;
    case MaterialClass::cutout: return Pipe::solid_cut;
    case MaterialClass::road: return cut ? Pipe::road_cut : Pipe::road;
    case MaterialClass::lit: return cut ? Pipe::lit_cut : Pipe::lit;
    case MaterialClass::paint: return cut ? Pipe::paint_cut : Pipe::paint;
    case MaterialClass::glass: return Pipe::glass;
    case MaterialClass::blend_add: return m.shine_texture.valid() ? Pipe::road_added : Pipe::blend;
    case MaterialClass::blend_lerp:
    case MaterialClass::decal: return Pipe::blend;
    case MaterialClass::sky: return m.writes_depth ? Pipe::sky : Pipe::sky_over;
    }
    return Pipe::solid;
}

SubmeshRecord submesh_record(const world::Submesh &s, std::uint32_t first_index, std::uint32_t first_vertex)
{
    SubmeshRecord r;
    r.first_index = first_index + s.first_index;
    r.index_count = s.index_count;
    r.first_vertex = static_cast<std::int32_t>(first_vertex);
    if (!s.bounds.empty()) {
        r.center = core::vec4(s.bounds.center(), 1);
        r.half_size = core::vec4(s.bounds.half_size(), 0);
    }
    r.half_size.w = s.cone.can_cull() ? std::sin(s.cone.angle) : 1.0f;
    r.cone = core::vec4(s.cone.axis, 0);
    return r;
}

} // namespace

std::uint32_t Shelf::slot_of(world::TextureRef t, std::uint32_t otherwise) const
{
    if (!t.valid() || t.library.index >= libraries.size()) return otherwise;
    if (const auto &picture = pictures[t.library.index]) return picture->slot;
    const auto &library = libraries[t.library.index];
    return library && t.texture.index < library->textures.size() ? library->textures[t.texture.index] : otherwise;
}

world::LightSource Shelf::light_source_of(world::TextureRef t) const
{
    if (!t.valid() || t.library.index >= libraries.size()) return world::LightSource::none;
    const auto &library = libraries[t.library.index];
    return library && t.texture.index < library->light_sources.size() ? library->light_sources[t.texture.index] : world::LightSource::none;
}

StockLibrary::~StockLibrary()
{
    for (const std::uint32_t slot : textures) stock.textures_.remove(slot);
    if (has_geometry) stock.geometry_.remove(geometry);
    std::lock_guard hold(stock.tables_lock_);
    stock.submeshes_.remove(first_submesh, submesh_count);
    stock.surfaces_.remove(first_surface, surface_count);
    stock.weights_.remove(first_weight, weight_count);
}

StockScenery::~StockScenery()
{
    std::lock_guard hold(stock.tables_lock_);
    stock.objects_.remove(first_object, static_cast<std::uint32_t>(instances.size()));
}

StockDynamicMesh::~StockDynamicMesh()
{
    if (has_geometry) stock.geometry_.remove(geometry);
    std::lock_guard hold(stock.tables_lock_);
    stock.submeshes_.remove(mesh.first_submesh, static_cast<std::uint32_t>(mesh.submeshes.size()));
}

Stock::Stock(Card &card, core::JobPool *jobs)
    : memory_(card.memory()), textures_(card.textures()), jobs_(jobs), copies_(card.copies()), geometry_(memory_, sizeof(PackedVertex)), submeshes_(memory_, 16384),
      objects_(memory_, 8192), surfaces_(memory_, 2048), weights_(memory_, 16384) {}

std::shared_ptr<const Shelf> Stock::shelf() const
{
    std::lock_guard hold(shelf_lock_);
    return shelf_;
}

template <class F>
void Stock::change_shelf(F &&change)
{
    std::shared_ptr<const Shelf> old;                   // goes after the lock does: what it held last may lock the tables
    std::lock_guard hold(shelf_lock_);
    auto next = std::make_shared<Shelf>(*shelf_);
    change(*next);
    next->chunks = geometry_.chunks();
    next->submeshes = submeshes_.shown();
    next->objects = objects_.shown();
    next->surfaces = surfaces_.shown();
    next->weights = weights_.shown();
    next->submesh_records = submeshes_.copy();
    next->object_records = objects_.copy();
    old = std::move(shelf_);
    shelf_ = std::move(next);
}

core::Result<bool> Stock::add_textures(const world::AssetLibrary &assets, StockLibrary &to, Uploader &load)
{
    std::vector<ImageInfo> kinds;
    const std::uint32_t largest = memory_.largest_picture();
    for (const world::Texture &t : assets.textures) {
        kinds.push_back({.width = static_cast<std::uint32_t>(t.width), .height = static_cast<std::uint32_t>(t.height), .levels = static_cast<std::uint32_t>(t.levels),
                         .use = ImageUse::sampled | ImageUse::shown | ImageUse::copied_to});
        if (kinds.back().width > largest || kinds.back().height > largest) return bad(assets, "texture " + t.name + " is larger than the card takes");
    }
    memory_.expect(kinds);
    const struct Forget {                               // what does not come after all is waited for no longer
        Memory &memory;
        ~Forget() { memory.expect({}); }
    } forget{memory_};
    std::vector<std::shared_ptr<Image>> images;
    for (const world::Texture &t : assets.textures) {
        auto image = memory_.image(kinds[images.size()]);
        if (!image) return bad(assets, image.error());
        for (int level = 0; level < t.levels; ++level)
            load.to_image(*image, static_cast<std::uint32_t>(level), std::as_bytes(std::span(t.rgba)).subspan(t.level_offset(level), t.level_bytes(level)));
        images.push_back(std::move(*image));
    }
    for (std::size_t i = 0; i < images.size(); ++i) {
        const world::Texture &t = assets.textures[i];
        const auto slot = textures_.add(images[i], {t.wrap_u == world::Wrap::repeat, t.wrap_v == world::Wrap::repeat, t.smooth, t.blend_levels, t.level_bias, true, t.smooth_when_small});
        if (!slot) return bad(assets, slot.error());
        to.textures.push_back(*slot);
        to.light_sources.push_back(t.light_source);
    }
    return true;
}

core::Result<bool> Stock::add_meshes(const world::AssetLibrary &assets, StockLibrary &to, Uploader &load)
{
    std::size_t vertex_count = 0, index_count = 0;
    for (const world::Mesh &m : assets.meshes) {
        StockMesh s;
        s.first_vertex = static_cast<std::uint32_t>(vertex_count);
        s.vertex_count = static_cast<std::uint32_t>(m.vertices.size());
        s.first_index = static_cast<std::uint32_t>(index_count);
        s.index_count = static_cast<std::uint32_t>(m.indices.size());
        s.has_bones = !m.bones.empty();
        for (const world::Submesh &part : m.submeshes)
            s.submeshes.push_back({part.material.index, part.bounds.empty() ? Vec3{} : part.bounds.center(), part.bounds.empty() ? 0 : core::length(part.bounds.half_size()), part.first_index,
                                    part.index_count});
        vertex_count += m.vertices.size();
        index_count += m.indices.size();
        to.meshes.push_back(std::move(s));
    }
    if (vertex_count > 0xffffffffu / sizeof(PackedVertex) || index_count > 0x3fffffffu) return bad(assets, "too many triangles for one library");
    if (vertex_count == 0) return true;

    const core::BigBlockOwner owner(core::BigBlock::triangles);
    std::vector<PackedVertex> vertices(vertex_count);
    std::vector<std::uint32_t> indices(index_count);
    auto copy = [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i) {
            const world::Mesh &m = assets.meshes[i];
            pack(m.vertices, std::span(vertices).subspan(to.meshes[i].first_vertex, m.vertices.size()));
            std::copy(m.indices.begin(), m.indices.end(), indices.begin() + static_cast<std::ptrdiff_t>(to.meshes[i].first_index));
        }
    };
    if (jobs_) jobs_->parallel_for(assets.meshes.size(), 32, copy);
    else copy(0, assets.meshes.size());

    auto place = geometry_.add(load, std::as_bytes(std::span(vertices)), indices);
    if (!place) return bad(assets, place.error());
    to.geometry = *place;
    to.has_geometry = true;
    for (StockMesh &m : to.meshes) {
        m.chunk = place->chunk;
        m.first_vertex += place->first_vertex;
        m.first_index += place->first_index;
    }
    return true;
}

core::Result<bool> Stock::fill_tables(const world::AssetLibrary &assets, StockLibrary &to, Uploader &load)
{
    std::vector<SubmeshRecord> submeshes;
    std::vector<SurfaceRecord> surfaces;
    std::vector<std::uint32_t> weights;
    for (std::size_t i = 0; i < assets.meshes.size(); ++i) {
        const world::Mesh &m = assets.meshes[i];
        StockMesh &s = to.meshes[i];
        s.first_submesh = static_cast<std::uint32_t>(submeshes.size());
        s.first_weight = static_cast<std::uint32_t>(weights.size());
        for (const world::Submesh &part : m.submeshes) submeshes.push_back(submesh_record(part, s.first_index, s.first_vertex));
        for (const world::BoneWeight &w : m.bones) weights.push_back(pack(w));
    }
    for (const world::Material &m : assets.materials) surfaces.push_back(surface_record(m.light, m.gloss_in_alpha));

    std::lock_guard hold(tables_lock_);
    const auto a = submeshes_.add(load, submeshes), b = surfaces_.add(load, surfaces), c = weights_.add(load, weights);
    const auto loaded = load.finish();
    // `to` gives back what it got, all or some
    if (a) to.first_submesh = *a, to.submesh_count = static_cast<std::uint32_t>(submeshes.size());
    if (b) to.first_surface = *b, to.surface_count = static_cast<std::uint32_t>(surfaces.size());
    if (c) to.first_weight = *c, to.weight_count = static_cast<std::uint32_t>(weights.size());
    if (!loaded) submeshes_.write_anew(), surfaces_.write_anew(), weights_.write_anew();
    if (!a) return bad(assets, a.error());
    if (!b) return bad(assets, b.error());
    if (!c) return bad(assets, c.error());
    if (!loaded) return bad(assets, loaded.error());
    if (!submeshes.empty()) submeshes_.publish();       // pictures alone change no table
    if (!surfaces.empty()) surfaces_.publish();
    if (!weights.empty()) weights_.publish();
    for (StockMesh &m : to.meshes) {
        m.first_submesh += to.first_submesh;
        m.first_weight += to.first_weight;
    }
    return true;
}

core::Result<world::LibraryId> Stock::add_library(const world::AssetLibrary &assets)
{
    if (const auto fine = check(assets); !fine) return core::Error{fine.error()};
    auto to = std::make_shared<StockLibrary>(*this);
    to->name = assets.name;
    const std::unique_ptr<Uploader> load = copies_.uploader();              // one lot of copies for all of it
    if (const auto done = add_textures(assets, *to, *load); !done) return core::Error{done.error()};
    if (const auto done = add_meshes(assets, *to, *load); !done) return core::Error{done.error()};
    if (const auto done = fill_tables(assets, *to, *load); !done) return core::Error{done.error()};

    for (std::size_t i = 0; i < assets.materials.size(); ++i) {
        const world::Material &m = assets.materials[i];
        StockMaterial s;
        s.pipe = pipe_of(m);
        s.blended = world::is_blended(m.kind);
        s.sky = m.kind == MaterialClass::sky;
        if (m.texture.valid()) s.texture = to->textures[m.texture.index], s.light_source = to->light_sources[m.texture.index];
        if (m.shine_texture.valid()) s.shine_texture = to->textures[m.shine_texture.index];
        for (const world::TextureId id : m.pictures) s.pictures.push_back(id.valid() ? to->textures[id.index] : TextureTable::kWhite);
        s.pictures_per_second = m.pictures_per_second;
        s.pictures_in_real_time = m.pictures_in_real_time;
        s.in_between = std::max(m.in_between, 1);
        s.slot = m.slot;
        s.takes_paint = (m.kind == MaterialClass::paint || m.kind == MaterialClass::lit) && (m.slot == world::TextureSlot::skin || m.slot == world::TextureSlot::skin_second) && !m.light.in_vertices;
        s.surface = to->first_surface + static_cast<std::uint32_t>(i);
        const float cut = m.kind == MaterialClass::cutout && m.alpha_cut <= 0 ? 0.5f : m.alpha_cut;
        s.flags = (m.gloss_in_alpha ? kGloss : 0u) | (m.kind != MaterialClass::blend_add ? kCovers : 0u) |
                  static_cast<std::uint32_t>(std::clamp(m.layer, 0, 3)) << kLayerShift |
                  static_cast<std::uint32_t>(std::clamp(std::ceil(cut * 255.0f), 0.0f, 255.0f)) << kCutShift;
        s.tests_depth = m.tests_depth;
        s.writes_depth = m.writes_depth && !s.sky;
        s.sorted = m.sorted;
        s.order = m.order;
        s.scroll = m.scroll;
        to->materials.push_back(std::move(s));
    }
    for (const world::Model &m : assets.models) {
        StockModel s;
        auto count = [&](std::uint32_t mesh) { s.most_submeshes = std::max(s.most_submeshes, static_cast<std::uint32_t>(assets.meshes[mesh].submeshes.size())); };
        std::uint32_t before = 0;
        for (const world::ModelLod &l : m.lods) {
            s.lods.push_back({l.mesh.index, l.faces_camera, before});
            before += static_cast<std::uint32_t>(assets.meshes[l.mesh.index].submeshes.size());
            count(l.mesh.index);
        }
        s.flip_book = m.flip_book;
        s.is_cloth = same_but_for_places(assets, m.flip_book);
        if (s.is_cloth) to->cloths.push_back(static_cast<std::uint32_t>(to->models.size()));
        s.motion = m.motion;
        to->models.push_back(std::move(s));
    }

    world::LibraryId id;
    change_shelf([&](Shelf &s) {
        id.index = static_cast<std::uint32_t>(s.libraries.size());
        s.libraries.push_back(to);
        s.pictures.emplace_back();
    });
    core::log_info("{}: {} pictures, {} meshes, {} submeshes, {} vertices, {} triangles on the card; {} MB in all", assets.name, assets.textures.size(), assets.meshes.size(),
                   to->submesh_count, to->geometry.vertex_count, to->geometry.index_count / 3, memory_.used() >> 20);
    return id;
}

core::Result<SceneryId> Stock::add_scenery(world::LibraryId library, std::span<const world::Instance> instances, const world::SurfaceRanks &ranks)
{
    const auto there = shelf();
    if (library.index >= there->libraries.size() || !there->libraries[library.index]) return core::Error{"a scenery of a library that is not there"};
    auto to = std::make_shared<StockScenery>(*this);
    to->library = there->libraries[library.index];
    if (!ranks.first.empty() && ranks.first.size() != instances.size()) return core::Error{to->library->name + ": the ranks are of another scenery"};
    std::vector<ObjectRecord> objects;
    for (const world::Instance &i : instances) {
        if (i.model.index >= to->library->models.size()) return core::Error{to->library->name + ": the scenery has a model that is not there"};
        if (const std::uint32_t first = ranks.first.empty() ? world::kNone : ranks.first[objects.size()]; first != world::kNone) {
            const StockModel &model = to->library->models[i.model.index];
            const std::size_t end = model.lods.empty() ? 0 : model.lods.back().first_rank + to->library->meshes[model.lods.back().mesh].submeshes.size();
            if (first + end > ranks.ranks.size()) return core::Error{to->library->name + ": there are too few ranks"};
        }
        objects.push_back(object_record(i.current, i.tint));
        to->first_mark.push_back(to->mark_count);
        to->mark_count += to->library->models[i.model.index].most_submeshes;
    }
    {
        std::lock_guard hold(tables_lock_);
        const std::unique_ptr<Uploader> load = copies_.uploader();
        const auto first = objects_.add(*load, objects);
        const auto loaded = load->finish();
        if (!first) return core::Error{first.error()};
        to->first_object = *first;
        if (!loaded) {
            objects_.write_anew();
            objects_.remove(*first, static_cast<std::uint32_t>(objects.size()));
            return core::Error{loaded.error()};
        }
        objects_.publish();
    }
    to->instances.assign(instances.begin(), instances.end());
    to->ranks = ranks;
    SceneryId id;
    change_shelf([&](Shelf &s) {
        id.index = static_cast<std::uint32_t>(s.sceneries.size());
        s.sceneries.push_back(to);
    });
    return id;
}

core::Result<world::DynamicMeshId> Stock::add_dynamic_mesh(world::LibraryId library, world::MeshId mesh)
{
    const auto there = shelf();
    if (library.index >= there->libraries.size() || !there->libraries[library.index]) return core::Error{"a changing mesh of a library that is not there"};
    const auto from = there->libraries[library.index];
    if (mesh.index >= from->meshes.size()) return core::Error{from->name + ": a changing mesh that is not there"};
    const StockMesh &old = from->meshes[mesh.index];
    auto to = std::make_shared<StockDynamicMesh>(*this);
    to->library = from;
    to->mesh = old;

    // its own copy of the vertices, and of the indices too: both of a draw lie in one pair of buffers
    const std::unique_ptr<Uploader> load = copies_.uploader();
    auto place = geometry_.reserve(old.vertex_count, old.index_count);
    if (!place) return core::Error{place.error()};
    to->geometry = *place;
    to->has_geometry = true;
    const std::vector<Chunk> chunks = geometry_.chunks();
    load->copy(chunks[old.chunk].vertices, std::uint64_t{old.first_vertex} * sizeof(PackedVertex), chunks[place->chunk].vertices, std::uint64_t{place->first_vertex} * sizeof(PackedVertex),
               std::uint64_t{old.vertex_count} * sizeof(PackedVertex));
    load->copy(chunks[old.chunk].indices, std::uint64_t{old.first_index} * 4, chunks[place->chunk].indices, std::uint64_t{place->first_index} * 4, std::uint64_t{old.index_count} * 4);
    if (const auto loaded = load->finish(); !loaded) return core::Error{loaded.error()};
    to->mesh.chunk = place->chunk;
    to->mesh.first_vertex = place->first_vertex;
    to->mesh.first_index = place->first_index;

    std::vector<SubmeshRecord> records;
    for (std::uint32_t i = 0; i < old.submeshes.size(); ++i) {
        SubmeshRecord r = (*there->submesh_records)[old.first_submesh + i];
        r.first_index = r.first_index - old.first_index + place->first_index;
        r.first_vertex = static_cast<std::int32_t>(place->first_vertex);
        r.half_size = {r.half_size.x * 1.2f + 0.3f, r.half_size.y * 1.2f + 0.3f, r.half_size.z * 1.2f + 0.3f, 1};     // a dent moves a vertex by less
        records.push_back(r);
    }
    {
        std::lock_guard hold(tables_lock_);
        const std::unique_ptr<Uploader> more = copies_.uploader();
        const auto first = submeshes_.add(*more, records);
        const auto loaded = more->finish();
        if (!first || !loaded) {
            if (first) submeshes_.remove(*first, static_cast<std::uint32_t>(records.size()));
            if (!loaded) submeshes_.write_anew();
            to->mesh.submeshes.clear();
            return core::Error{first ? loaded.error() : first.error()};
        }
        to->mesh.first_submesh = *first;
        submeshes_.publish();
    }
    world::DynamicMeshId id;
    change_shelf([&](Shelf &s) {
        id.index = static_cast<std::uint32_t>(s.dynamic_meshes.size());
        s.dynamic_meshes.push_back(to);
    });
    return id;
}

core::Result<world::TextureRef> Stock::add_picture(int width, int height)
{
    if (width <= 0 || height <= 0) return core::Error{"a picture without a size"};
    auto image = memory_.image({.width = static_cast<std::uint32_t>(width), .height = static_cast<std::uint32_t>(height),
                                .use = ImageUse::sampled | ImageUse::shown | ImageUse::copied_to});
    if (!image) return core::Error{image.error()};
    const std::vector<std::byte> black(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    const std::unique_ptr<Uploader> load = copies_.uploader();
    load->to_image(*image, 0, black);
    if (const auto loaded = load->finish(); !loaded) return core::Error{loaded.error()};
    const auto slot = textures_.add(*image, {false, false, true, true, 0});
    if (!slot) return core::Error{slot.error()};
    world::TextureRef out;
    out.texture.index = 0;
    change_shelf([&](Shelf &s) {
        out.library.index = static_cast<std::uint32_t>(s.libraries.size());
        s.libraries.emplace_back();
        s.pictures.push_back(std::make_shared<StockPicture>(textures_, *image, *slot));
    });
    return out;
}

void Stock::remove(world::LibraryId library)
{
    change_shelf([&](Shelf &s) { if (library.index < s.libraries.size()) s.libraries[library.index] = nullptr; });
}
void Stock::remove(SceneryId scenery)
{
    change_shelf([&](Shelf &s) { if (scenery.index < s.sceneries.size()) s.sceneries[scenery.index] = nullptr; });
}
void Stock::remove(world::DynamicMeshId mesh)
{
    change_shelf([&](Shelf &s) { if (mesh.index < s.dynamic_meshes.size()) s.dynamic_meshes[mesh.index] = nullptr; });
}
void Stock::remove(world::TextureRef picture)
{
    change_shelf([&](Shelf &s) { if (picture.library.index < s.pictures.size()) s.pictures[picture.library.index] = nullptr; });
}

} // namespace render
