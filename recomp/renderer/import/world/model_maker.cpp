#include "import/world/model_maker.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <set>

#include "import/common/seen_pixels.h"

namespace disc {
namespace {

constexpr float kRadiusMargin = 4;                      // metres the game adds to a thing's radius
constexpr float kPagesPerSecond = 30;                   // of every flip book

// All a box may reach when it turns about the z of its origin.
core::Aabb turned_all_round(const core::Aabb &b)
{
    if (b.empty()) return b;
    const float x = std::max(std::abs(b.low.x), std::abs(b.high.x)), y = std::max(std::abs(b.low.y), std::abs(b.high.y));
    const float r = core::length(core::Vec2{x, y});
    return {{-r, -r, b.low.z}, {r, r, b.high.z}};
}

void move(Solid &solid, core::Vec3 by)
{
    auto shift = [&](core::Aabb &b) { b = {b.low + by, b.high + by}; };
    for (Part &part : solid.parts) {
        for (PartVertex &v : part.vertices) v.position += by;
        shift(part.bounds);
    }
    shift(solid.bounds);
    solid.pivot.origin += by;
}

using Corners = std::array<core::Vec3, 3>;

std::vector<Corners> triangles_of(const Solid &solid)
{
    std::vector<Corners> all;
    for (const Part &part : solid.parts)
        for (std::size_t i = 0; !part.hidden && i + 2 < part.triangles.size(); i += 3)
            all.push_back({part.vertices[part.triangles[i]].position, part.vertices[part.triangles[i + 1]].position, part.vertices[part.triangles[i + 2]].position});
    return all;
}

std::set<std::uint32_t> pictures_of(const Solid &solid)
{
    std::set<std::uint32_t> all;
    for (const Part &part : solid.parts)
        if (!part.hidden) all.insert(part.picture.value);
    return all;
}

bool same_triangle(const Corners &a, const Corners &b)              // wound the same way, from whichever corner
{
    constexpr float kSame = 0.02f;                      // metres
    for (std::size_t turn = 0; turn < 3; ++turn) {
        bool same = true;
        for (std::size_t i = 0; same && i < 3; ++i) {
            const core::Vec3 way = a[i] - b[(i + turn) % 3];
            same = std::abs(way.x) <= kSame && std::abs(way.y) <= kSame && std::abs(way.z) <= kSame;
        }
        if (same) return true;
    }
    return false;
}

} // namespace

ModelMaker::ModelMaker(LibraryBuilder &builder, std::vector<Solid> &solids, std::vector<Solid> &shared, TrackReport &report)
    : builder_(builder), report_(report)
{
    for (std::vector<Solid> *list : {&solids, &shared})
        for (Solid &solid : *list) {
            Pages &pages = solids_[solid.hash.value];
            if (pages.empty() || (solid.flip_book_page && pages.front()->flip_book_page)) pages.push_back(&solid);
        }
}

const ModelMaker::Pages &ModelMaker::pages_of(core::NameHash model) const
{
    static const Pages none;
    const auto at = solids_.find(model.value);
    return at == solids_.end() ? none : at->second;
}

std::optional<core::Vec3> ModelMaker::origin_of(core::NameHash model) const
{
    const auto at = origins_.find(model.value);
    return at == origins_.end() ? std::nullopt : std::optional(at->second);
}

bool ModelMaker::stands_at(core::NameHash model, core::Vec3 origin)
{
    const auto [at, fresh] = origins_.emplace(model.value, origin);
    if (fresh)
        for (Solid *page : pages_of(model)) move(*page, -origin);
    return at->second == origin;
}

world::MeshId ModelMaker::mesh_of(Solid &solid, const MeshWish &wish)
{
    const auto [at, fresh] = meshes_.try_emplace(&solid);
    if (fresh) {
        at->second = builder_.add_mesh(solid, wish);
        ++report_.placed_solids;
    }
    return at->second;
}

void ModelMaker::note_missing(core::NameHash name)
{
    std::vector<std::string> &names = report_.missing_models;
    std::string text = std::format("{:08x}", name.value);
    if (std::find(names.begin(), names.end(), text) == names.end()) names.push_back(std::move(text));
}

void ModelMaker::add_motion(world::Model &model, const Solid &solid)
{
    const world::RigidMotion *motion = &solid.motion;
    if (motion->frames.empty() && solid.motion_of.valid()) {
        const Pages &other = pages_of(solid.motion_of);
        if (!other.empty()) motion = &other.front()->motion;
        if (motion->frames.empty()) ++report_.missing_motions;
    }
    if (motion->frames.empty()) return;
    model.motion = *motion;
    ++report_.moving;
    report_.waiting += motion->waits_for_trigger;
    const auto origin = origins_.find(solid.hash.value);
    if (origin != origins_.end())                       // the frames are the world's too
        for (core::Affine &frame : model.motion.frames) frame = core::translation(-origin->second) * frame * core::translation(origin->second);
    const core::Aabb still = model.bounds;
    for (const core::Affine &frame : model.motion.frames) model.bounds.join(core::transformed(still, frame));
}

world::ModelId ModelMaker::model_of(const SceneryKind &kind)
{
    const auto [known, fresh] = models_.try_emplace(kind);
    if (!fresh) return known->second;

    world::Model model;
    model.hash = kind.lods.front().model;
    model.radius = kind.radius + kRadiusMargin;
    const Solid *nearest = nullptr;
    bool one_missing = false;
    for (const SceneryKind::Lod &level : kind.lods) {
        if (!level.model.valid()) continue;
        const float smallest = std::max(seen_size_of_pixels(static_cast<float>(level.smallest_pixels)), world::kSmallestDrawn);
        const Pages &pages = pages_of(level.model);
        if (pages.empty()) {                            // the game draws nothing at this distance
            note_missing(level.model);
            one_missing = true;
            continue;
        }
        if (one_missing) ++report_.hole_in_levels;
        const world::MeshId mesh = mesh_of(*pages.front(), {});
        model.lods.push_back({mesh, smallest, level.faces_camera});
        core::Aabb box = builder_.so_far()[mesh].bounds;
        if (!nearest) {
            nearest = pages.front();
            model.name = nearest->name;
            if (pages.size() > 1) {
                for (Solid *page : pages) {
                    const world::MeshId page_mesh = mesh_of(*page, {});
                    box.join(builder_.so_far()[page_mesh].bounds);
                    model.flip_book.meshes.push_back(page_mesh);
                }
                model.flip_book.meshes_per_second = kPagesPerSecond;
                ++report_.flip_books;
            }
        }
        model.bounds.join(level.faces_camera ? turned_all_round(box) : box);
    }
    if (!nearest) return known->second;
    add_motion(model, *nearest);
    return known->second = builder_.add_model(std::move(model));
}

bool ModelMaker::starts_anywhere(const SceneryKind &kind) const
{
    for (const SceneryKind::Lod &level : kind.lods) {
        const Pages &pages = pages_of(level.model);
        if (pages.empty()) continue;
        const Solid &shown = *pages.front();
        return shown.starts_anywhere && !shown.motion.frames.empty() && !shown.motion.waits_for_trigger;
    }
    return false;
}

const Solid *ModelMaker::still_solid(const SceneryKind &kind) const
{
    const auto &lods = kind.lods;
    if (lods[0].faces_camera || lods[1].model.valid() || lods[2].model.valid()) return nullptr;
    const Pages &pages = pages_of(lods[0].model);
    if (pages.size() != 1 || !pages.front()->motion.frames.empty() || pages.front()->motion_of.valid()) return nullptr;
    for (const Part &part : pages.front()->parts) {
        const PictureRecord *picture = builder_.picture_record(part.picture);
        if (!part.hidden && (!picture || picture->blend != BlendWord::opaque || picture->see_through || !picture->writes_depth)) return nullptr;
    }
    return pages.front();
}

bool ModelMaker::same_shape_other_pictures(const SceneryKind &a, const SceneryKind &b) const
{
    if (a.lods[0].smallest_pixels != b.lods[0].smallest_pixels) return false;
    const Solid *one = still_solid(a), *other = still_solid(b);
    if (!one || !other || pictures_of(*one) == pictures_of(*other)) return false;
    const std::vector<Corners> mine = triangles_of(*one), its = triangles_of(*other);
    auto all_in = [](const std::vector<Corners> &these, const std::vector<Corners> &those) {
        return std::all_of(these.begin(), these.end(), [&](const Corners &t) { return std::any_of(those.begin(), those.end(), [&](const Corners &o) { return same_triangle(t, o); }); });
    };
    return !mine.empty() && mine.size() == its.size() && all_in(mine, its) && all_in(its, mine);
}

world::ModelId ModelMaker::sky_model(core::NameHash name)
{
    const Pages &pages = pages_of(name);
    if (pages.empty()) return {};
    Solid &solid = *pages.front();
    // what is blended over the sky comes after it
    std::stable_sort(solid.parts.begin(), solid.parts.end(), [&](const Part &a, const Part &b) {
        auto rank = [&](const Part &part) {
            const PictureRecord *picture = builder_.picture_record(part.picture);
            return picture && picture->see_through ? 1000 + picture->order : 0;
        };
        return rank(a) < rank(b);
    });
    world::Model model;
    model.name = solid.name;
    model.hash = name;
    const world::MeshId mesh = mesh_of(solid, {.sky = true});
    model.lods.push_back({mesh, 0, false});
    model.bounds = builder_.so_far()[mesh].bounds;
    model.radius = core::length(core::Vec3{std::max(-model.bounds.low.x, model.bounds.high.x), std::max(-model.bounds.low.y, model.bounds.high.y),
                                           std::max(-model.bounds.low.z, model.bounds.high.z)});
    return builder_.add_model(std::move(model));
}

} // namespace disc
