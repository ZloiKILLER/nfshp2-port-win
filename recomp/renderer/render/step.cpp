#include "render/step.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <tuple>
#include <unordered_map>

#include "world/camera.h"

namespace render {
namespace {

using world::InstanceFlag;

// A list sorted by one number: near to far, or far to near, with the draws of one state together.
struct Order {
    std::uint64_t key = 0;
    std::uint32_t turn = 0;             // among those of one key: ViewPlanner::turn_of
    std::uint32_t index = 0;
    friend bool operator<(const Order &a, const Order &b) { return std::tie(a.key, a.turn, a.index) < std::tie(b.key, b.turn, b.index); }
};

struct Item {
    enum class Kind : std::uint8_t { submesh, particle, ribbon } kind = Kind::submesh;
    Bucket state;                       // submesh
    Candidate candidate;
    std::uint32_t index = 0;            // particle: its record; ribbon: which one
    bool tests_depth = true;
};

std::uint64_t depth_bits(float ahead) { return static_cast<std::uint64_t>(std::clamp(ahead, 0.0f, 16000.0f) * 1024.0f); }          // 24 bits

std::uint64_t state_bits(const Bucket &b)
{
    return static_cast<std::uint64_t>(b.pipe) << 23 | (std::uint64_t{b.vertex_chunk} & 0x3ffu) << 13 | static_cast<std::uint64_t>(b.stencil) << 5 |
           (b.tests_depth ? 1u : 0u) | (b.writes_depth ? 2u : 0u);
}

bool same_state(const Bucket &a, const Bucket &b)            // but for the window
{
    return a.part == b.part && a.pipe == b.pipe && a.vertex_chunk == b.vertex_chunk && a.index_chunk == b.index_chunk && a.tests_depth == b.tests_depth &&
           a.writes_depth == b.writes_depth && a.stencil == b.stencil;
}

struct OpenBucket {                     // still being filled
    Bucket bucket;
    std::vector<Candidate> candidates;
};

// Lists that are filled anew for each view; kept by each thread, for new memory every step costs more than the work itself.
struct Desk {
    std::vector<Item> items;
    std::vector<Order> order;
    std::vector<ParticleRecord> particles;
    std::vector<OpenBucket> open;       // those in use are the first ones
    void clear()
    {
        items.clear();
        order.clear();
        particles.clear();
    }
};

// The windows of one row after another, each taking in as much as it can.
std::uint32_t place_in_order(const TextureTable &textures, std::vector<TextureWindow> &windows, std::span<std::uint32_t> of_one)
{
    if (windows.empty() || !textures.place(windows.back(), of_one)) textures.place(windows.emplace_back(), of_one);
    return static_cast<std::uint32_t>(windows.size() - 1);
}

// The picture on a surface now, a slot. look: the instance's own, if it has one.
std::uint32_t texture_of(const StockMaterial &material, const world::InstanceLook *look, const Frame &frame, const StepContext &context)
{
    std::uint32_t texture = picture_at(material, frame);
    if (material.slot == world::TextureSlot::mirror) texture = context.mirror ? context.mirror->slot : TextureTable::kBlack;
    if (material.slot != world::TextureSlot::none && look) texture = context.shelf->slot_of(look->textures[static_cast<std::size_t>(material.slot)], texture);
    return texture;
}

// What shines by itself in that picture.
world::LightSource light_source_of(const StockMaterial &material, const world::InstanceLook *look, const StepContext &context)
{
    const world::TextureRef own = material.slot != world::TextureSlot::none && look ? look->textures[static_cast<std::size_t>(material.slot)] : world::TextureRef{};
    return own.valid() ? context.shelf->light_source_of(own) : material.light_source;
}

// The same surface under the shadows of a car's side mirrors; itself: nothing solid and lit.
Pipe shaded_by_mirrors(Pipe pipe)
{
    switch (pipe) {
    case Pipe::lit: return Pipe::lit_shaded;
    case Pipe::lit_cut: return Pipe::lit_shaded_cut;
    case Pipe::paint: return Pipe::paint_shaded;
    case Pipe::paint_cut: return Pipe::paint_shaded_cut;
    default: return pipe;
    }
}

bool of_a_player(ViewKind kind) { return kind == ViewKind::main || kind == ViewKind::player_two; }

// The cloth of a flag by its model and by how far ahead of the clock it is; a number in Step::skinned.
using Cloths = std::map<std::pair<const StockModel *, float>, std::uint32_t>;

std::uint8_t cut_of(float alpha) { return static_cast<std::uint8_t>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255)); }

class ViewPlanner {
public:
    ViewPlanner(const Frame &frame, const View &view, const Step &step, const StepContext &context, const std::vector<std::uint32_t> &skinned_of,
                const std::vector<std::uint32_t> &shaded_by, const Cloths &cloth_of,
                const std::unordered_map<const StockMaterial *, std::uint32_t> &slide_of, Desk &desk)
        : frame_(frame), view_(view), step_(step), context_(context), skinned_of_(skinned_of), shaded_by_(shaded_by), cloth_of_(cloth_of), slide_of_(slide_of),
          forward_(core::normalize(view.current.forward)), items_(desk.items), order_(desk.order), unsorted_particles_(desk.particles), open_(desk.open)
    {
        desk.clear();
        plan_.view.kind = view.kind;
        plan_.view.face = view.face;
        plan_.view.player = view.player;
        plan_.view.previous = view.cut ? view.current : view.previous;
        plan_.view.current = view.current;
        plan_.view.cut = view.cut;
        plan_.view.place = view.place;
        plan_.view.mirrored = view.mirrored;
        plan_.view.stretch = view.stretch;
        plan_.view.layer = view.layer;
        plan_.view.picture_width = view.picture_width;
        plan_.view.picture_height = view.picture_height;
        plan_.view.lines = view.lines;
        plan_.view.draws_sky = view.draws_sky;
        plan_.view.draws_effects = view.draws_effects;
        plan_.view.fog = view.fog;
        plan_.view.trail = view.trail;
        plan_.view.shift = view.shift;
        plan_.view.previous_grey = view.cut ? view.grey : view.previous_grey;
        plan_.view.grey = view.grey;
        plan_.view.farthest = view.farthest;
        plan_.view.light = view.light;
    }

    ViewPlan make()
    {
        if (step_.scenery)
            for (const VisibleInstance &v : view_.scenery)
                if (v.index < step_.scenery->instances.size()) {
                    scenery_number_ = v.index;
                    add_scenery(v);
                }
        scenery_number_ = world::kNone;
        for (const VisibleInstance &v : view_.instances)
            if (v.index < frame_.instances.size()) {
                pair_ = v.index < shaded_by_.size() ? shaded_by_[v.index] : 0;
                add_instance(v);
            }
        pair_ = 0;
        if (view_.draws_effects) {
            const std::uint8_t here = only_in(view_.kind);
            for (const ParticleBatch &b : frame_.particles)
                if (b.views & here) note_cloud(b);
            for (const ParticleBatch &b : frame_.particles)
                if (b.views & here) add_particles(b);
            for (std::uint32_t i = 0; i < frame_.world_triangles.size(); ++i)
                if (frame_.world_triangles[i].views & here) add_ribbon(i);
        }
        sort();
        return std::move(plan_);
    }

private:
    float ahead(core::Vec3 at) const { return core::dot(at - view_.current.position, forward_); }

    std::uint32_t light_of(const world::Instance &i) const
    {
        const std::uint32_t light = i.light != world::kNone ? i.light : view_.light;
        return light < frame_.light_rigs.size() ? light + 1 : 0;
    }

    void add_scenery(const VisibleInstance &v)
    {
        const world::Instance &i = step_.scenery->instances[v.index];
        const StockLibrary &library = *step_.scenery->library;
        const StockModel &model = library.models[i.model.index];
        if (v.lod >= model.lods.size()) return;
        const std::uint8_t *ranks = step_.scenery->ranks_of(v.index, model.lods[v.lod]);
        const bool raised = view_.kind == ViewKind::reflection_face && i.flags.has(InstanceFlag::raised_in_reflection);
        if (model.lives()) {
            if (!raised) return add_moving(i, library, model, v.lod, nullptr, world::kNone, ranks);
            world::Instance higher = i;
            higher.current.origin.z += world::kRaisedInReflection;
            higher.previous.origin.z += world::kRaisedInReflection;
            return add_moving(higher, library, model, v.lod, nullptr, world::kNone, ranks);
        }
        Bucket state;
        state.part = Part::world;
        add_mesh(library, library.meshes[model.lods[v.lod].mesh], i, i.current, step_.scenery->first_object + v.index, step_.scenery->first_mark[v.index],
                 (model.lods[v.lod].faces_camera ? std::uint32_t{kFacesCamera} : 0u) | (raised ? std::uint32_t{kRaised} : 0u), state, ranks);
    }

    void add_instance(const VisibleInstance &v)
    {
        const world::Instance &i = frame_.instances[v.index];
        if (view_.kind == ViewKind::mirror && i.flags.has(InstanceFlag::not_in_mirror)) return;
        if (view_.kind == ViewKind::reflection_face && i.flags.has(InstanceFlag::not_in_reflection)) return;
        const Shelf &shelf = *context_.shelf;
        const StockDynamicMesh *changed =
            i.dynamic_mesh.valid() && i.dynamic_mesh.index < shelf.dynamic_meshes.size() ? shelf.dynamic_meshes[i.dynamic_mesh.index].get() : nullptr;
        const StockLibrary *library = i.library.valid() && i.library.index < shelf.libraries.size() ? shelf.libraries[i.library.index].get()
                                      : !i.library.valid() && step_.scenery                         ? step_.scenery->library.get()
                                                                                                    : nullptr;
        if (!library || i.model.index >= library->models.size()) return;
        const StockModel &model = library->models[i.model.index];
        if (v.lod >= model.lods.size()) return;
        add_moving(i, *library, model, v.lod, v.lod == 0 ? changed : nullptr, skinned_of_[v.index], nullptr);
    }

    void add_moving(const world::Instance &i, const StockLibrary &library, const StockModel &model, std::uint32_t lod, const StockDynamicMesh *changed, std::uint32_t skinned,
                    const std::uint8_t *ranks)
    {
        std::uint32_t mesh = model.lods[lod].mesh;
        if (const auto cloth = cloth_of_.find({&model, i.ahead_seconds}); cloth != cloth_of_.end() && i.flip_book_page < 0) skinned = cloth->second;
        else if (const std::size_t pages = model.flip_book.meshes.size(); pages > 0) {
            const double by_clock = std::floor((frame_.scene_seconds + static_cast<double>(i.ahead_seconds)) * static_cast<double>(model.flip_book.meshes_per_second));
            const std::size_t page = i.flip_book_page >= 0 ? static_cast<std::size_t>(i.flip_book_page) : static_cast<std::size_t>(std::max(by_clock, 0.0));
            mesh = model.flip_book.meshes[page % pages].index;
            if (library.meshes[mesh].submeshes.size() != library.meshes[model.lods[lod].mesh].submeshes.size()) ranks = nullptr;
        }
        Mover m;
        m.current = i.current;
        m.previous = i.flags.has(InstanceFlag::jumped) ? i.current : i.previous;
        m.current_spin = i.current_spin;
        m.previous_spin = i.flags.has(InstanceFlag::jumped) ? i.current_spin : i.previous_spin;
        if (!model.motion.frames.empty() && !(model.motion.waits_for_trigger && i.motion_seconds < 0)) m.motion = &model.motion;
        m.motion_seconds = i.motion_seconds;
        m.ahead_seconds = i.ahead_seconds;
        m.motion_frames = i.motion_seconds < 0 ? frames_of_a_round(model.motion, frame_.animation_step) : static_cast<std::uint32_t>(model.motion.frames.size());
        m.faces_camera = model.lods[lod].faces_camera;
        m.tint = i.tint;

        Bucket state;
        if (i.flags.has(InstanceFlag::cockpit)) state.part = Part::cockpit;
        else if (i.flags.has(InstanceFlag::no_ao)) state.part = Part::cars;
        else state.part = Part::moving;
        if (state.part == Part::cockpit || state.part == Part::cars) state.stencil = kCarStencil;
        if (state.part == Part::cockpit) plan_.has_cockpit = true;
        const std::uint32_t object = kMoving | static_cast<std::uint32_t>(plan_.movers.size());
        const core::Affine now = place_of(m, 1, frame_.scene_seconds, frame_.scene_seconds - frame_.previous_scene_seconds, view_.current.position);
        plan_.movers.push_back(m);
        const std::uint32_t flags = i.flags.has(InstanceFlag::under_floor) ? std::uint32_t{kUnderFloor} : 0u;
        if (skinned != world::kNone) {
            const SkinnedMesh &s = step_.skinned[skinned];
            StockMesh moved = library.meshes[s.mesh];
            moved.first_submesh = kMoving | s.first_submesh;
            moved.first_vertex = s.first_vertex;
            state.vertex_chunk = kSkinnedVertices;
            note_moved(moved, state);
            add_mesh(library, moved, i, now, object, world::kNone, flags, state, ranks);
        } else {
            note_moved(changed ? changed->mesh : library.meshes[mesh], state);
            add_mesh(changed ? *changed->library : library, changed ? changed->mesh : library.meshes[mesh], i, now, object, world::kNone, flags, state, ranks);
        }
    }

    void note_moved(const StockMesh &mesh, const Bucket &state)             // of the mover that came last
    {
        // the faces round a car are seen alone, and the mirror's picture has no dashboard
        if (view_.kind == ViewKind::reflection_face || (view_.kind == ViewKind::mirror && state.part == Part::cockpit)) return;
        plan_.moved.push_back({static_cast<std::uint32_t>(plan_.movers.size() - 1), state.vertex_chunk == kSkinnedVertices ? kSkinnedVertices : mesh.chunk, mesh.chunk, mesh.first_index,
                               mesh.index_count, static_cast<std::int32_t>(mesh.first_vertex), state.part == Part::cockpit, state.part == Part::moving});
    }

    void add_mesh(const StockLibrary &library, const StockMesh &mesh, const world::Instance &i, const core::Affine &now, std::uint32_t object, std::uint32_t first_mark,
                  std::uint32_t flags, Bucket state, const std::uint8_t *ranks)
    {
        const world::InstanceLook *look = i.look < frame_.looks.size() ? &frame_.looks[i.look] : nullptr;
        if (state.vertex_chunk != kSkinnedVertices) state.vertex_chunk = mesh.chunk;
        state.index_chunk = mesh.chunk;
        const Part part = state.part;
        for (std::uint32_t s = 0; s < mesh.submeshes.size(); ++s) {
            const StockMaterial &material = library.materials[mesh.submeshes[s].material];
            if (material.sky && !view_.draws_sky) continue;
            if (material.blended && material.sorted && view_.kind == ViewKind::reflection_face) continue;           // light beams, waterfalls: the paint shows none
            Item item;
            item.state = state;
            item.state.pipe = material.pipe;
            item.state.tests_depth = material.tests_depth;
            item.state.writes_depth = material.writes_depth;
            if (material.sky) item.state.part = Part::sky;
            else if (material.blended && part == Part::cockpit) item.state.part = Part::cockpit_see_through;
            else if (material.blended) item.state.part = material.sorted || part == Part::cars ? Part::see_through : Part::see_through_world;
            if (material.sky || material.blended) item.state.stencil = 0;
            const bool shaded = pair_ != 0 && shaded_by_mirrors(material.pipe) != material.pipe;
            if (shaded) item.state.pipe = shaded_by_mirrors(material.pipe);
            plan_.has_paint |= material.pipe == Pipe::paint || material.pipe == Pipe::paint_cut || material.pipe == Pipe::glass;

            Candidate &c = item.candidate;
            c.object = object;
            c.submesh = mesh.first_submesh + s;
            c.textures = texture_of(material, look, frame_, context_) | material.shine_texture << 16;
            c.light = light_of(i) | (shaded ? pair_ << kPairShift : 0u);
            c.surface = material.takes_paint && look && look->has_paint ? kMoving | (i.look * 2 + (material.flags & kGloss)) : material.surface;
            c.surface |= static_cast<std::uint32_t>(light_source_of(material, look, context_)) << kLightShift;
            c.seen = item.state.part == Part::world ? first_mark + s : world::kNone;
            c.flags = flags | material.flags;
            if (material.blended && (c.flags >> kLayerShift & 3u) == 0) c.flags |= static_cast<std::uint32_t>(std::clamp(view_.layer.least, 0, 3)) << kLayerShift;
            if (part == Part::cockpit || material.sky) c.flags |= kAlwaysDrawn;
            if (material.scrolls()) c.flags |= slide_of_.at(&material) << kSlideShift;
            if (ranks) c.flags |= std::uint32_t{std::min<std::uint8_t>(ranks[s], world::kHighestRank)} << kRankShift;

            const float d = ahead(now.point(mesh.submeshes[s].center));
            std::uint64_t key = static_cast<std::uint64_t>(item.state.part) << 60;
            if (material.blended) {
                key |= see_through_key(material.order, material.sorted, d);
            } else if (material.sky) {                  // what lies over the rest of it comes last
                key |= static_cast<std::uint64_t>(material.pipe == Pipe::sky_over) << 58 | state_bits(item.state) << 24;
            } else {
                const float edge = d - mesh.submeshes[s].radius;
                const std::uint64_t band = part == Part::cars || part == Part::cockpit || edge < 30 ? 0 : edge < 100 ? 1 : edge < 300 ? 2 : 3;
                key |= band << 58 | state_bits(item.state) << 24 | depth_bits(edge);
            }
            push(item, key, material.blended ? turn_of(material.sorted) : world::kNone);
        }
    }

    // See-through scenery of one key goes by its number and not as the view lists it, for that order changes with the camera: two sheets of
    // water in one plane would change places. Of sorted ones the later comes first, as the game has it. All else comes after, as it was added.
    std::uint32_t turn_of(bool sorted) const { return scenery_number_ == world::kNone || !sorted ? scenery_number_ : ~scenery_number_; }

    // Lower order first; within it what is sorted goes far to near.
    static std::uint64_t see_through_key(int order, bool sorted, float away)
    {
        const std::uint64_t o = static_cast<std::uint64_t>(std::clamp(order, -32768, 32767) + 32768);
        return o << 26 | (sorted ? std::uint64_t{1} << 25 | (0xffffffu - depth_bits(away)) : 0u);
    }

    // Where a glow comes among the clouds: ParticleBatch::around_clouds. The middle is that of the game, which takes the mean of what the
    // depth buffer holds: of one over the distance.
    void note_cloud(const ParticleBatch &b)
    {
        if (b.around_clouds || b.blend != Blend::lerp || b.alpha_cut > 0) return;
        Cloud c;
        c.order = b.order;
        float sum = 0;
        std::size_t count = 0;
        for (const Particle &p : b.particles) {
            const float d = ahead(p.position);
            c.start = std::min(c.start, d), c.end = std::max(c.end, d);
            if (d > 0.05f) sum += 1 / d, ++count;
        }
        if (count == 0) return;
        c.middle = static_cast<float>(count) / sum;
        clouds_.push_back(c);
    }
    float around_clouds(int order, float away) const
    {
        constexpr float kPast = 0.01f;
        float behind = away, before = away;
        bool nearer = false;
        for (const Cloud &c : clouds_) {
            if (c.order != order) continue;
            if (c.middle < away) behind = std::max(behind, c.end + kPast), nearer = true;
            else before = std::min(before, c.start - kPast);
        }
        return nearer ? behind : before;                // of clouds one in the other it is behind the near one's puffs, whatever else covers it then
    }

    void add_particles(const ParticleBatch &b)
    {
        constexpr float kHard = 0.01f;                  // metres: as good as cut, and yet one of a cloud with soft edges
        const bool solid = b.alpha_cut > 0 && b.blend == Blend::lerp && b.tests_depth;
        const std::uint32_t texture = context_.shelf->slot_of(b.texture, TextureTable::kWhite);
        const float shines = 2 * static_cast<float>(context_.shelf->light_source_of(b.texture));
        for (const Particle &p : b.particles) {
            ParticleRecord r;
            r.before = p.previous_position;
            r.now = p.position;
            r.size = {p.previous_size.x, p.previous_size.y, p.size.x, p.size.y};
            r.angle = {p.previous_angle, p.angle};
            r.color_before = p.previous_colour;
            r.color_now = p.colour;
            r.uv = {p.uv.low.x, p.uv.low.y, p.uv.high.x, p.uv.high.y};
            r.uv_before = {p.previous_uv.low.x, p.previous_uv.low.y, p.previous_uv.high.x, p.previous_uv.high.y};
            r.along = p.along;
            r.kind = {b.soft_depth > 0 ? std::max(b.soft_depth * p.soft, kHard) : 0.0f, b.depth_bias, b.blend == Blend::lerp ? 1 + std::clamp(b.alpha_cut, 0.0f, 1.0f) : 0.0f,
                      (b.fogged && !solid ? 1.0f : 0.0f) + shines};
            r.texture = texture;
            const float d = ahead(p.position);
            if (d < -std::max(p.size.x, p.size.y) && ahead(p.previous_position) < -std::max(p.size.x, p.size.y)) continue;
            if (solid) {                                // the depth sorts them
                r.kind.x = 0;
                solid_particles_.push_back(r);
                continue;
            }
            Item item;
            item.kind = Item::Kind::particle;
            item.index = static_cast<std::uint32_t>(unsorted_particles_.size());
            item.tests_depth = b.tests_depth;
            unsorted_particles_.push_back(r);
            push(item, static_cast<std::uint64_t>(Part::see_through) << 60 | see_through_key(b.order, true, b.around_clouds ? around_clouds(b.order, d) : d));
        }
    }

    void add_ribbon(std::uint32_t which)
    {
        const WorldTriangles &t = frame_.world_triangles[which];
        if (t.indices.empty() || t.vertices.empty()) return;
        float away = 0;
        for (const WorldVertex &v : t.vertices) away = std::max(away, ahead(v.position));
        Item item;
        item.kind = Item::Kind::ribbon;
        item.index = which;
        if (t.solid) return solid_ribbons_.push_back(which);
        const bool on_ground = t.order < 0;             // these keep the order they come in
        item.state.part = on_ground ? Part::see_through_world : Part::see_through;
        push(item, static_cast<std::uint64_t>(item.state.part) << 60 | see_through_key(t.order, !on_ground, away));
    }

    void push(const Item &item, std::uint64_t key, std::uint32_t turn = world::kNone)
    {
        order_.push_back({key, turn, static_cast<std::uint32_t>(items_.size())});
        items_.push_back(item);
    }

    void sort()
    {
        std::sort(order_.begin(), order_.end());
        plan_.candidates.reserve(order_.size());
        std::uint32_t first_index = 0;
        std::vector<std::uint32_t> ribbon_first;
        for (const WorldTriangles &t : frame_.world_triangles) {
            ribbon_first.push_back(first_index);
            first_index += static_cast<std::uint32_t>(t.indices.size());
        }
        auto ribbon = [&](std::uint32_t which) {
            return Run{Run::Kind::ribbon, ribbon_first[which], static_cast<std::uint32_t>(frame_.world_triangles[which].indices.size()), which, true, false, step_.ribbon_windows[which]};
        };
        for (const std::uint32_t which : solid_ribbons_) plan_.solid_effects.push_back(ribbon(which));
        for (const ParticleRecord &r : solid_particles_) add_particle(plan_.solid_effects, r, true);
        for (const Order &o : order_) {
            const Item &item = items_[o.index];
            if (item.kind == Item::Kind::submesh) {
                add_submesh(item);
            } else if (item.kind == Item::Kind::particle) {
                close_buckets();
                add_particle(plan_.see_through, unsorted_particles_[item.index], item.tests_depth);
            } else {
                close_buckets();
                (item.state.part == Part::see_through_world ? plan_.see_through_world : plan_.see_through).push_back(ribbon(item.index));
            }
        }
        close_buckets();
    }

    void add_particle(std::vector<Run> &runs, ParticleRecord r, bool tests_depth)
    {
        const std::span<std::uint32_t> texture(&r.texture, 1);
        const bool soft = r.kind.x > 0;
        if (runs.empty() || runs.back().kind != Run::Kind::particles || runs.back().tests_depth != tests_depth || runs.back().soft != soft ||
            !context_.textures->place(runs.back().window, texture)) {
            runs.push_back({Run::Kind::particles, static_cast<std::uint32_t>(plan_.particle_records.size()), 0, 0, tests_depth, soft, {}});
            context_.textures->place(runs.back().window, texture);
        }
        ++runs.back().count;
        plan_.particle_records.push_back(r);
    }

    // Into the first bucket of its state whose window has room for its pictures. What must keep its order, the see-through things and the
    // sky, all of which lies at one depth, goes into the last one or a new one.
    void add_submesh(const Item &item)
    {
        std::vector<Run> *runs = item.state.part == Part::see_through           ? &plan_.see_through
                                 : item.state.part == Part::see_through_world   ? &plan_.see_through_world
                                 : item.state.part == Part::cockpit_see_through ? &plan_.cockpit_see_through
                                                                                : nullptr;
        if (open_count_ > 0 && !same_state(open_[0].bucket, item.state)) close_buckets();
        const bool in_order = runs || item.state.part == Part::sky;
        const bool second = item.state.pipe == Pipe::road || item.state.pipe == Pipe::road_cut || item.state.pipe == Pipe::road_added;
        std::array<std::uint32_t, 2> numbers{item.candidate.textures & 0xffffu, item.candidate.textures >> 16};
        const std::span<std::uint32_t> pictures(numbers.data(), second ? 2 : 1);
        std::size_t to = in_order && open_count_ > 0 ? open_count_ - 1 : 0;
        while (to < open_count_ && (open_[to].candidates.size() >= kDrawsOfARow || !context_.textures->place(open_[to].bucket.window, pictures))) ++to;
        if (to == open_count_) {
            if (runs) {
                close_buckets();
                to = 0;
                runs->push_back({Run::Kind::bucket, static_cast<std::uint32_t>(plan_.buckets.size()), 1, 0, item.state.tests_depth, false, {}});
            }
            if (open_.size() == to) open_.emplace_back();
            open_[to].bucket = item.state;
            context_.textures->place(open_[to].bucket.window, pictures);
            open_count_ = to + 1;
        }
        open_[to].candidates.push_back(item.candidate);
        open_[to].candidates.back().textures = numbers[0] | numbers[1] << 16;
    }

    void close_buckets()
    {
        for (std::size_t i = 0; i < open_count_; ++i) {
            OpenBucket &o = open_[i];
            o.bucket.first = static_cast<std::uint32_t>(plan_.candidates.size());
            o.bucket.count = static_cast<std::uint32_t>(o.candidates.size());
            std::uint32_t triangles = 0;
            for (Candidate &c : o.candidates) {
                c.bucket = static_cast<std::uint32_t>(plan_.buckets.size());
                triangles += ((c.submesh & kMoving) != 0 ? step_.skinned_submeshes[c.submesh & ~kMoving] : (*context_.shelf->submesh_records)[c.submesh]).index_count / 3;
            }
            plan_.triangles += triangles;
            if (o.bucket.part == Part::world) {
                plan_.world_count += o.bucket.count;
                plan_.world_triangles += triangles;
            }
            plan_.candidates.insert(plan_.candidates.end(), o.candidates.begin(), o.candidates.end());
            plan_.buckets.push_back(o.bucket);
            o.candidates.clear();
        }
        open_count_ = 0;
    }

    const Frame &frame_;
    const View &view_;
    const Step &step_;
    const StepContext &context_;
    const std::vector<std::uint32_t> &skinned_of_, &shaded_by_;
    const Cloths &cloth_of_;
    const std::unordered_map<const StockMaterial *, std::uint32_t> &slide_of_;
    core::Vec3 forward_;
    ViewPlan plan_;
    std::vector<Item> &items_;
    std::vector<Order> &order_;
    std::uint32_t scenery_number_ = world::kNone;               // of the thing being added; none: it is no scenery
    std::uint32_t pair_ = 0;                                    // of side mirrors that shade the thing being added
    std::vector<ParticleRecord> &unsorted_particles_;
    std::vector<OpenBucket> &open_;
    std::size_t open_count_ = 0;
    std::vector<std::uint32_t> solid_ribbons_;                  // of Frame::world_triangles
    std::vector<ParticleRecord> solid_particles_;
    struct Cloud {
        int order = 0;
        float middle = 0, start = 1e9f, end = 0;                // metres ahead: its middle, its nearest puff, its farthest
    };
    std::vector<Cloud> clouds_;
};

// Which pictures slide over their surface: each such material gets a place in the list of offsets.
void number_the_slides(const StockLibrary &library, std::unordered_map<const StockMaterial *, std::uint32_t> &slide_of, std::vector<world::TextureScroll> &scrolls)
{
    for (const StockMaterial &m : library.materials)
        if (m.scrolls() && !slide_of.contains(&m) && scrolls.size() < kMostSlides) {
            slide_of[&m] = static_cast<std::uint32_t>(scrolls.size());
            scrolls.push_back(m.scroll);
        } else if (m.scrolls() && !slide_of.contains(&m)) {
            slide_of[&m] = 0;
        }
}

// What of a mesh keeps light off: the solid parts, whole; the ones with holes and the glass each by itself. What only adds light does not.
void add_casters(const Frame &frame, const StepContext &context, const world::Instance &i, const StockLibrary &library, const StockMesh &mesh, std::vector<ShadowPlan::Caster> &out)
{
    constexpr float kGlass = 0.6f;                      // of the light glass keeps off
    ShadowPlan::Caster c;
    c.place.current = i.current;
    c.place.previous = i.flags.has(InstanceFlag::jumped) ? i.current : i.previous;
    c.place.current_spin = i.current_spin;
    c.place.previous_spin = i.flags.has(InstanceFlag::jumped) ? i.current_spin : i.previous_spin;
    c.place.tint = i.tint;
    c.chunk = mesh.chunk;
    c.first_vertex = static_cast<std::int32_t>(mesh.first_vertex);
    const world::InstanceLook *look = i.look < frame.looks.size() ? &frame.looks[i.look] : nullptr;
    bool goes_on = false;                               // the last one is this instance's
    for (const StockSubmesh &s : mesh.submeshes) {
        const StockMaterial &material = library.materials[s.material];
        if (s.index_count == 0 || material.sky || (material.blended && !(material.flags & kCovers))) continue;
        const std::uint32_t cut = material.flags >> kCutShift & 0xffu;
        c.first_index = mesh.first_index + s.first_index;
        c.index_count = s.index_count;
        c.opacity = material.blended ? kGlass : 1.0f;
        c.cut = cut > 0 ? (static_cast<float>(cut) - 0.25f) / 255.0f : 0.0f;                    // as cull_emit.comp gives it
        c.texture = cut > 0 ? texture_of(material, look, frame, context) : 0;
        if (goes_on && c.cut == 0 && out.back().cut == 0 && out.back().opacity == c.opacity && out.back().first_index + out.back().index_count == c.first_index)
            out.back().index_count += c.index_count;
        else out.push_back(c);
        goes_on = true;
    }
}

// Each object is taken as the view that shows it largest has it: a car has other parts for each size it is seen at, and one shadow.
void plan_shadows(const Frame &frame, Step &step, const StepContext &context)
{
    struct Seer {
        const View *view = nullptr;
        float shown = 1;                                // its picture's height
        std::vector<std::uint32_t> lod_of;              // by instance; kNone: not there
    };
    std::vector<Seer> seers;
    for (const ViewKind kind : {ViewKind::main, ViewKind::player_two, ViewKind::mirror})
        for (const View &v : frame.views)
            if (v.kind == kind) seers.push_back({&v, kind == ViewKind::mirror ? kMirrorShown : 1.0f, std::vector<std::uint32_t>(frame.instances.size(), world::kNone)});
    for (Seer &by : seers)
        for (const VisibleInstance &v : by.view->instances)
            if (v.index < frame.instances.size() && !(by.view->kind == ViewKind::mirror && frame.instances[v.index].flags.has(InstanceFlag::not_in_mirror))) by.lod_of[v.index] = v.lod;
    std::vector<bool> somewhere(frame.instances.size(), false);
    for (const View &v : frame.views)
        for (const VisibleInstance &i : v.instances)
            if (i.index < somewhere.size()) somewhere[i.index] = true;

    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> casters;                  // by owner; taken out once they are used
    for (std::uint32_t i = 0; i < frame.instances.size(); ++i)
        if (frame.instances[i].flags.has(InstanceFlag::casts_shadow)) casters[frame.instances[i].owner].push_back(i);
    const Shelf &shelf = *context.shelf;
    for (const Shadow &s : frame.shadows) {
        if ((s.strength <= 0 && s.lamp_count == 0) || s.bounds.empty()) continue;
        const auto parts = casters.find(s.owner);
        if (parts == casters.end()) continue;
        ShadowPlan plan;
        plan.shadow = s;
        plan.seen = seers.empty() ? 1.0f : 0.0f;
        const Seer *best = nullptr;
        float largest = 0;
        for (const Seer &by : seers) {
            if ((s.views & only_in(by.view->kind)) == 0) continue;
            const float seen = by.shown * world::seen_size(by.view->current, s.current.point(s.bounds.center()), core::length(s.bounds.half_size()));
            plan.seen = std::max(plan.seen, seen);
            if (best && seen <= largest) continue;
            if (std::any_of(parts->second.begin(), parts->second.end(), [&](std::uint32_t i) { return by.lod_of[i] != world::kNone; })) best = &by, largest = seen;
        }
        for (const std::uint32_t index : parts->second) {
            const world::Instance &i = frame.instances[index];
            if (!i.library.valid() || i.library.index >= shelf.libraries.size() || !shelf.libraries[i.library.index]) continue;
            const StockLibrary &library = *shelf.libraries[i.library.index];
            if (i.model.index >= library.models.size() || library.models[i.model.index].lods.empty()) continue;
            const StockModel &model = library.models[i.model.index];
            const std::uint32_t last = static_cast<std::uint32_t>(model.lods.size() - 1), wanted = best ? best->lod_of[index] : world::kNone;
            if (best && wanted == world::kNone && somewhere[index]) continue;               // another view's
            const std::uint32_t lod = wanted != world::kNone ? std::min(wanted, last) : last;
            const StockDynamicMesh *changed =
                lod == 0 && i.dynamic_mesh.valid() && i.dynamic_mesh.index < shelf.dynamic_meshes.size() ? shelf.dynamic_meshes[i.dynamic_mesh.index].get() : nullptr;
            if (changed) add_casters(frame, context, i, *changed->library, changed->mesh, plan.casters);
            else add_casters(frame, context, i, library, library.meshes[model.lods[lod].mesh], plan.casters);
        }
        casters.erase(parts);
        if (plan.casters.empty()) continue;
        for (ShadowPlan::Caster &c : plan.casters) {
            if (c.cut <= 0) continue;
            const std::span<std::uint32_t> texture(&c.texture, 1);
            while (c.window < plan.windows.size() && !context.textures->place(plan.windows[c.window], texture)) ++c.window;
            if (c.window == plan.windows.size()) context.textures->place(plan.windows.emplace_back(), texture);
        }
        std::stable_sort(plan.casters.begin(), plan.casters.end(), [](const ShadowPlan::Caster &a, const ShadowPlan::Caster &b) {
            return (a.cut > 0) != (b.cut > 0) ? b.cut > 0 : a.window < b.window;
        });
        step.shadows.push_back(std::move(plan));
    }
}

// The side mirrors that shade their cars in a player's view: those it shows, each as strong as its size there makes it. shaded_by: for each
// instance the pair that does, from 1; 0: none. Empty: nothing in the view is shaded.
void plan_side_mirrors(const Frame &frame, const View &view, Step &step, const StepContext &context, std::vector<std::uint32_t> &shaded_by)
{
    constexpr float kSeen = 0.002f, kSeenWell = 0.004f;                                     // world::seen_size of a mirror: a pixel or two
    constexpr Vec3 kRound{0.02f, 0.02f, 0.02f};
    if (!of_a_player(view.kind) || frame.light_rigs.size() + 1 >= 1u << kPairShift) return;
    struct Pair {
        std::uint32_t number = 0, count = 0;
    };
    std::unordered_map<std::uint64_t, Pair> pairs;                                          // by owner
    const Shelf &shelf = *context.shelf;
    for (const SideMirror &mirror : frame.side_mirrors) {
        if (mirror.instance >= frame.instances.size() || mirror.bounds.empty()) continue;
        const world::Instance &i = frame.instances[mirror.instance];
        const auto here = std::find_if(view.instances.begin(), view.instances.end(), [&](const VisibleInstance &v) { return v.index == mirror.instance; });
        if (here == view.instances.end()) continue;
        const float seen = world::seen_size(view.current, i.current.point(mirror.bounds.center()), core::length(mirror.bounds.half_size()));
        if (seen <= kSeen) continue;
        const auto of_car = std::find_if(frame.shadows.begin(), frame.shadows.end(), [&](const Shadow &s) { return s.owner == i.owner; });
        if (of_car == frame.shadows.end() || of_car->strength <= 0) continue;
        if (!i.library.valid() || i.library.index >= shelf.libraries.size() || !shelf.libraries[i.library.index]) continue;
        const StockLibrary &library = *shelf.libraries[i.library.index];
        if (i.model.index >= library.models.size() || library.models[i.model.index].lods.empty()) continue;
        const StockModel &model = library.models[i.model.index];
        const std::uint32_t lod = std::min(here->lod, static_cast<std::uint32_t>(model.lods.size() - 1));
        SideMirrorPlan plan;
        Shadow &s = plan.cast.shadow;
        s.owner = i.owner;
        s.current = i.current;
        s.previous = i.flags.has(InstanceFlag::jumped) ? i.current : i.previous;
        s.bounds = {mirror.bounds.low - kRound, mirror.bounds.high + kRound};
        s.light = of_car->light;
        s.strength = of_car->strength * std::min((seen - kSeen) / (kSeenWell - kSeen), 1.0f);
        plan.cast.seen = seen;
        const StockDynamicMesh *changed =
            lod == 0 && i.dynamic_mesh.valid() && i.dynamic_mesh.index < shelf.dynamic_meshes.size() ? shelf.dynamic_meshes[i.dynamic_mesh.index].get() : nullptr;
        if (changed) add_casters(frame, context, i, *changed->library, changed->mesh, plan.cast.casters);
        else add_casters(frame, context, i, library, library.meshes[model.lods[lod].mesh], plan.cast.casters);
        std::erase_if(plan.cast.casters, [](const ShadowPlan::Caster &c) { return c.cut > 0; });          // with no windows for their pictures
        Pair &pair = pairs[i.owner];
        if (plan.cast.casters.empty() || pair.count == std::tuple_size_v<SideMirrorPair>) continue;
        if (pair.number == 0) pair.number = ++step.side_mirror_pairs;
        plan.pair = pair.number, plan.side = pair.count++;
        step.side_mirrors.push_back(std::move(plan));
    }
    if (pairs.empty()) return;
    shaded_by.assign(frame.instances.size(), 0);
    for (std::size_t n = 0; n < frame.instances.size(); ++n) {
        const world::Instance &i = frame.instances[n];
        if (const auto pair = pairs.find(i.owner); pair != pairs.end() && !i.flags.has(InstanceFlag::cockpit)) shaded_by[n] = pair->second.number;
    }
    for (const SideMirror &mirror : frame.side_mirrors)
        if (mirror.instance < shaded_by.size()) shaded_by[mirror.instance] = 0;
}

void plan_ground_shades(const Frame &frame, Step &step, const StepContext &context)
{
    for (const GroundShade &s : frame.ground_shades)
        if (s.strength > 0 && !s.box.empty() && s.texture.valid()) {
            GroundShadePlan &p = step.ground_shades.emplace_back(GroundShadePlan{s, context.shelf->slot_of(s.texture, TextureTable::kBlack), {}});
            context.textures->place(p.window, {&p.texture, 1});
        }
}

void plan_skins(const Frame &frame, Step &step, const StepContext &context, std::vector<std::uint32_t> &skinned_of)
{
    skinned_of.assign(frame.instances.size(), world::kNone);
    const Shelf &shelf = *context.shelf;
    for (const View &v : frame.views)
        for (const VisibleInstance &seen : v.instances) {
            if (seen.index >= frame.instances.size() || skinned_of[seen.index] != world::kNone) continue;
            const world::Instance &i = frame.instances[seen.index];
            if (i.first_bone >= frame.bones.size() || !i.library.valid() || i.library.index >= shelf.libraries.size() || !shelf.libraries[i.library.index]) continue;
            const std::shared_ptr<const StockLibrary> &library = shelf.libraries[i.library.index];
            if (i.model.index >= library->models.size() || seen.lod >= library->models[i.model.index].lods.size()) continue;
            SkinnedMesh s;
            s.library = library;
            s.mesh = library->models[i.model.index].lods[seen.lod].mesh;
            const StockMesh &mesh = library->meshes[s.mesh];
            if (!mesh.has_bones) continue;
            s.first_bone = i.first_bone;
            s.first_vertex = step.skinned_vertices;
            s.first_submesh = static_cast<std::uint32_t>(step.skinned_submeshes.size());
            for (std::uint32_t k = 0; k < mesh.submeshes.size(); ++k) {
                SubmeshRecord r = (*shelf.submesh_records)[mesh.first_submesh + k];
                r.first_vertex = static_cast<std::int32_t>(s.first_vertex);
                r.half_size = {r.half_size.x * 2 + 1, r.half_size.y * 2 + 1, r.half_size.z * 2 + 1, 1};                // arms and legs reach out of the box at rest
                step.skinned_submeshes.push_back(r);
            }
            step.skinned_vertices += mesh.vertex_count;
            skinned_of[seen.index] = static_cast<std::uint32_t>(step.skinned.size());
            step.skinned.push_back(std::move(s));
        }
}

// The cloth of the flags in the views, once for all that hang alike. As the original has it (animation_step), a flag goes from page to page
// instead.
void plan_cloths(const Frame &frame, Step &step, Cloths &cloth_of)
{
    if (frame.animation_step > 0) return;
    const auto add = [&](const std::shared_ptr<const StockLibrary> &library, const world::Instance &i) {
        if (!library || library->cloths.empty() || i.flip_book_page >= 0 || i.model.index >= library->models.size()) return;
        const StockModel &model = library->models[i.model.index];
        if (!model.is_cloth || !cloth_of.emplace(std::pair{&model, i.ahead_seconds}, static_cast<std::uint32_t>(step.skinned.size())).second) return;
        SkinnedMesh s;
        s.library = library;
        s.mesh = model.flip_book.meshes.front().index;
        s.pages = &model.flip_book;
        s.ahead_seconds = i.ahead_seconds;
        s.first_vertex = step.skinned_vertices;
        s.first_submesh = static_cast<std::uint32_t>(step.skinned_submeshes.size());
        const std::vector<SubmeshRecord> &records = *step.shelf->submesh_records;
        const StockMesh &mesh = library->meshes[s.mesh];
        for (std::uint32_t k = 0; k < mesh.submeshes.size(); ++k) {
            SubmeshRecord r = records[mesh.first_submesh + k];
            core::Aabb box;
            for (const world::MeshId page : model.flip_book.meshes) {
                const SubmeshRecord &p = records[library->meshes[page.index].first_submesh + k];
                const Vec3 center{p.center.x, p.center.y, p.center.z}, half{p.half_size.x, p.half_size.y, p.half_size.z};
                box.add(center - half);
                box.add(center + half);
            }
            r.first_vertex = static_cast<std::int32_t>(s.first_vertex);
            r.center = core::vec4((box.low + box.high) * 0.5f, r.center.w);
            r.half_size = core::vec4((box.high - box.low) * 0.5f, 1);
            step.skinned_submeshes.push_back(r);
        }
        step.skinned_vertices += mesh.vertex_count;
        step.skinned.push_back(std::move(s));
    };
    const Shelf &shelf = *step.shelf;
    for (const View &v : frame.views) {
        if (step.scenery && !step.scenery->library->cloths.empty())
            for (const VisibleInstance &seen : v.scenery)
                if (seen.index < step.scenery->instances.size()) add(step.scenery->library, step.scenery->instances[seen.index]);
        for (const VisibleInstance &seen : v.instances) {
            if (seen.index >= frame.instances.size()) continue;
            const world::Instance &i = frame.instances[seen.index];
            if (!i.library.valid() && step.scenery) add(step.scenery->library, i);
            else if (i.library.valid() && i.library.index < shelf.libraries.size()) add(shelf.libraries[i.library.index], i);
        }
    }
}

void plan_ribbons(const Frame &frame, Step &step, const StepContext &context)
{
    std::vector<RibbonVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<RibbonRecord> records;
    for (const WorldTriangles &t : frame.world_triangles) {
        const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
        for (const WorldVertex &v : t.vertices) vertices.push_back({v.previous_position, v.position, v.colour, v.uv});
        for (const std::uint32_t i : t.indices) indices.push_back(base + (i < t.vertices.size() ? i : 0));
        std::uint32_t texture = context.shelf->slot_of(t.texture, TextureTable::kWhite);
        context.textures->place(step.ribbon_windows.emplace_back(), {&texture, 1});
        records.push_back({{t.depth_bias, t.blend == Blend::lerp ? 1.0f : 0.0f, t.fogged && !t.solid ? 1.0f : 0.0f, static_cast<float>(t.layer)}, texture});
    }
    step.has_ribbons = !indices.empty();
    if (!step.has_ribbons) return;
    step.ribbon_vertices = step.memory->put(std::span<const RibbonVertex>(vertices));
    step.ribbon_indices = step.memory->put(std::span<const std::uint32_t>(indices));
    step.ribbon_records = step.memory->put(std::span<const RibbonRecord>(records));
}

bool past_whole(const Quad &q)
{
    if (q.blend != Blend::lerp || q.alpha_cut > 0 || q.mask.valid()) return false;
    const auto more = [](const QuadCorner &c) { return c.colour.w > 1 && c.colour.w < 2; };            // the console has no more; what is made whole whatever its picture has does
    return std::any_of(q.previous.begin(), q.previous.end(), more) || std::any_of(q.current.begin(), q.current.end(), more);
}

PlannedQuads planned(const std::vector<Quad> &quads, const StepContext &context, bool over_window = false)
{
    PlannedQuads out;
    out.quads.reserve(quads.size());
    for (const Quad &q : quads) {
        PlannedQuad p;
        p.previous = q.previous;
        p.current = q.current;
        if (q.texture.library == kViewPictures) p.texture = context.mirror ? context.mirror->slot : TextureTable::kBlack;
        else p.texture = context.shelf->slot_of(q.texture, TextureTable::kWhite);
        if (q.texture.valid()) p.texture = context.textures->read_as(p.texture, q.smooth, q.repeats);
        p.covers = q.blend == Blend::lerp;
        if (q.blend == Blend::take) p.lay = PlannedQuad::Lay::take;
        if (p.covers) p.cut = cut_of(q.alpha_cut);
        if (q.cell.high.x > q.cell.low.x) p.cell = {q.cell.low.x, q.cell.low.y, q.cell.high.x, q.cell.high.y};
        p.clip = q.clip;
        std::array<std::uint32_t, 2> shown{p.texture};
        const bool masked = q.mask.valid();
        if (masked) shown[1] = context.textures->read_as(context.shelf->slot_of(q.mask, TextureTable::kWhite), true, false);
        p.window = place_in_order(*context.textures, out.windows, {shown.data(), masked ? 2u : 1u});
        p.texture = shown[0];
        if (masked) p.mask = shown[1], p.mask_place = q.mask_place;
        p.past_whole = over_window && past_whole(q);
        out.quads.push_back(p);
        if (!p.past_whole) continue;
        for (const PlannedQuad::Lay lay : {PlannedQuad::Lay::turn, PlannedQuad::Lay::least}) p.lay = lay, out.quads.push_back(p);
    }
    return out;
}

void plan_quads(const Frame &frame, Step &step, const StepContext &context)
{
    step.clips = frame.clips;
    step.quads = planned(frame.quads, context, true);
    step.back_quads = planned(frame.back_quads, context);
    step.round_quads = planned(frame.round_quads, context);
}

} // namespace

std::span<const Bucket> ViewPlan::of(Part part) const
{
    const auto first = std::find_if(buckets.begin(), buckets.end(), [&](const Bucket &b) { return b.part == part; });
    const auto last = std::find_if(first, buckets.end(), [&](const Bucket &b) { return b.part != part; });
    return {first, last};
}

std::uint32_t picture_at(const StockMaterial &material, const Frame &frame)
{
    if (material.pictures.empty()) return material.texture;
    // Those in between follow each other step by step of the world: by the middle of the step, however the clock is rounded.
    const double seconds = material.pictures_in_real_time ? frame.real_seconds : frame.scene_seconds;
    const double clock = material.in_between > 1 ? seconds + 0.5 / 60 : seconds;
    std::size_t at = static_cast<std::size_t>(std::max(std::floor(clock * static_cast<double>(material.pictures_per_second)), 0.0));
    if (frame.animation_step > 0) at -= at % static_cast<std::size_t>(material.in_between);
    return material.pictures[at % material.pictures.size()];
}

std::uint32_t frames_of_a_round(const world::RigidMotion &motion, double animation_step)
{
    return static_cast<std::uint32_t>(motion.frames.size()) - (motion.ends_as_it_begins && animation_step <= 0 ? 1u : 0u);
}

core::Affine place_of(const Mover &m, float fraction, double seconds, double step_seconds, core::Vec3 eye)
{
    core::Affine at = fraction < 0 ? core::along(m.previous, m.current, fraction) : core::between(m.previous, m.current, fraction);
    if (m.faces_camera) {
        core::Vec2 away{at.origin.x - eye.x, at.origin.y - eye.y};
        const float d = core::length(away);
        away = d > 1e-6f ? away * (1 / d) : core::Vec2{1, 0};
        at.x = {away.x, away.y, 0};
        at.y = {-away.y, away.x, 0};
        at.z = {0, 0, 1};
    }
    const float spin = core::lerp(m.previous_spin, m.current_spin, fraction);
    if (spin != 0) at = at * core::rotation_y(spin);
    if (m.motion) {
        const std::vector<core::Affine> &frames = m.motion->frames;
        const double clock = m.motion_seconds >= 0 ? static_cast<double>(m.motion_seconds) - static_cast<double>(1 - fraction) * step_seconds : seconds + static_cast<double>(m.ahead_seconds);
        const double turn = std::max(clock, 0.0) * static_cast<double>(m.motion->frames_per_second), whole = std::floor(turn);
        const std::size_t first = static_cast<std::size_t>(whole) % m.motion_frames;
        at = at * core::between(frames[first], frames[(first + 1) % m.motion_frames], static_cast<float>(turn - whole));
    }
    return at;
}

core::Result<std::shared_ptr<const Step>> plan_step(const Frame &frame, const StepContext &context)
{
    for (const std::vector<Quad> *quads : {&frame.quads, &frame.back_quads, &frame.round_quads})
        for (const Quad &quad : *quads)
            if (quad.clip >= frame.clips.size()) return core::Error{"a quad with a clip the frame does not have"};
    const Shelf &shelf = *context.shelf;
    if (frame.scenery.valid() && (frame.scenery.index >= shelf.sceneries.size() || !shelf.sceneries[frame.scenery.index])) return core::Error{"the frame's scenery is not there"};

    static std::atomic<std::uint64_t> number = 0;
    auto step = std::make_shared<Step>();
    step->number = ++number;
    step->mirror = context.mirror;
    step->shelf = context.shelf;
    step->memory = std::make_unique<WrittenMemory>(context.buffers);
    step->previous_seconds = frame.previous_seconds;
    step->seconds = frame.seconds;
    step->previous_scene_seconds = frame.previous_scene_seconds;
    step->scene_seconds = frame.scene_seconds;
    step->animation_step = frame.animation_step;
    if (frame.scenery.valid()) step->scenery = shelf.sceneries[frame.scenery.index];
    step->bones = frame.bones;
    step->effects = frame.effects;

    std::vector<RigRecord> rigs{default_rig()};
    for (const world::LightRig &r : frame.light_rigs) rigs.push_back(rig_record(r));
    step->rigs = step->memory->put(std::span<const RigRecord>(rigs));
    std::vector<SurfaceRecord> paints(std::max<std::size_t>(frame.looks.size(), 1) * 2);
    for (std::size_t i = 0; i < frame.looks.size(); ++i)
        for (std::size_t gloss = 0; gloss < 2; ++gloss) paints[i * 2 + gloss] = surface_record(frame.looks[i].paint, gloss != 0);
    step->surfaces = step->memory->put(std::span<const SurfaceRecord>(paints));

    step->scrolls.push_back({});
    std::unordered_map<const StockMaterial *, std::uint32_t> slide_of;
    if (step->scenery) number_the_slides(*step->scenery->library, slide_of, step->scrolls);
    for (const auto &library : shelf.libraries)
        if (library) number_the_slides(*library, slide_of, step->scrolls);

    std::vector<std::uint32_t> skinned_of;
    std::vector<std::vector<std::uint32_t>> shaded_by(frame.views.size());
    Cloths cloth_of;
    plan_shadows(frame, *step, context);
    for (std::size_t i = 0; i < frame.views.size(); ++i) plan_side_mirrors(frame, frame.views[i], *step, context, shaded_by[i]);
    plan_ground_shades(frame, *step, context);
    plan_skins(frame, *step, context, skinned_of);
    plan_cloths(frame, *step, cloth_of);
    plan_ribbons(frame, *step, context);
    plan_quads(frame, *step, context);

    step->views.resize(frame.views.size());
    auto plan = [&](std::size_t first, std::size_t last) {
        static thread_local Desk desk;
        for (std::size_t i = first; i < last; ++i) step->views[i] = ViewPlanner(frame, frame.views[i], *step, context, skinned_of, shaded_by[i], cloth_of, slide_of, desk).make();
    };
    if (context.jobs) context.jobs->parallel_for(frame.views.size(), 1, plan);
    else plan(0, frame.views.size());
    step->has_surroundings = frame.surroundings.valid();
    if (step->has_surroundings) step->surroundings = shelf.slot_of(frame.surroundings, TextureTable::kBlack);
    for (ViewPlan &v : step->views) {
        if (v.view.trail.on()) v.trail_mask = shelf.slot_of(v.view.trail.mask, TextureTable::kBlack);
        std::vector<BucketRecord> buckets;
        for (const Bucket &b : v.buckets) buckets.push_back({b.first, b.count, b.index_chunk});
        v.candidates_on_card = step->memory->put(std::span<const Candidate>(v.candidates));
        v.buckets_on_card = step->memory->put(std::span<const BucketRecord>(buckets));
        v.particles = step->memory->put(std::span<const ParticleRecord>(v.particle_records));
        if (!v.candidates_on_card.buffer || !v.buckets_on_card.buffer) return core::Error{"no memory for what is to be drawn"};
    }

    if (frame.sun.strength > 0)
        for (const world::SunLayer &layer : frame.sun.layers) {
            SunRecord r;
            r.place = core::vec4(frame.sun.position, layer.behind_all ? 0.0f : 1.0f);
            r.size = {layer.size.x, layer.size.y, frame.sun.spot.x, frame.sun.spot.y};
            r.offset = {layer.offset.x, layer.offset.y, layer.angle, layer.sweep};
            r.color = layer.colour;
            r.color.w *= layer.intensity * frame.sun.strength;
            const world::TextureRef texture{frame.sun.library, context.past_white && layer.texture_past_white.valid() ? layer.texture_past_white : layer.texture};
            r.texture = shelf.slot_of(texture, TextureTable::kWhite);
            r.kind = (layer.adds ? 0u : 1u) | (shelf.light_source_of(texture) == world::LightSource::sun ? 2u : 0u);
            if (const std::span<std::uint32_t> slot(&r.texture, 1); step->sun_rows.empty() || !context.textures->place(step->sun_rows.back().window, slot)) {
                step->sun_rows.push_back({.first = static_cast<std::uint32_t>(step->sun.size())});
                context.textures->place(step->sun_rows.back().window, slot);
            }
            ++step->sun_rows.back().count;
            step->sun.push_back(r);
        }
    return std::shared_ptr<const Step>(std::move(step));
}

} // namespace render
