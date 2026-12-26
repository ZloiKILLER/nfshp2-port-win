#include "render/shadows.h"

#include <algorithm>
#include <cmath>

namespace render {
namespace {

constexpr std::uint32_t kLevels = 4, kSmallest = 128;
constexpr float kInner = 0.75f;                         // the part of a cell the object fills: the soft edge lies in the rest
// The soft edge reaches so many metres either way of the outline for each metre the object is above the place, and no farther than the last.
constexpr float kSoftRise = 0.07f, kSoftMost = 0.12f;
constexpr float kLampSeen = 0.022f, kLampSeenWell = 0.067f;             // world::seen_size: a smaller object has no lamps' shadows, a larger one all of them
constexpr float kLampReach = 12;                        // metres past the object along a lamp's ray, where its shadow has faded out (shadow_lamps.frag)
constexpr float kLampFloor = 2.5f;                      // how far below the object the road may lie where a lamp's shadow falls
constexpr std::uint16_t kBox[36] = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};

std::vector<std::uint16_t> box_indices(bool mirrored)   // a mirrored picture turns the faces round
{
    std::vector<std::uint16_t> out;
    for (std::size_t i = 0; i < 36; ++i) out.push_back(kBox[mirrored ? i / 3 * 3 + (2 - i % 3) : i]);
    return out;
}

std::uint32_t every_second_bit(std::uint32_t v)
{
    std::uint32_t out = 0;
    for (std::uint32_t i = 0; i < 16; ++i) out |= (v >> (i * 2) & 1u) << i;
    return out;
}

} // namespace

bool Shadows::aim(const ShadowPlan &plan, Vec3 light, float fraction, Cell &c)
{
    const Shadow &s = plan.shadow;
    const core::Affine at = core::between(s.previous, s.current, fraction);
    const Vec3 middle = at.point(s.bounds.center()), half = s.bounds.half_size();
    c.plan = &plan;
    c.middle = middle;
    const Vec3 ray = middle - light;
    const float away = core::length(ray);
    if (away <= core::length(half) * 1.1f) return false;                // the light is inside the object
    c.away = away;
    c.axis = ray * (1 / away);
    // the cell lies along the object, or across it if it is seen from its front
    const Vec3 along = at.x - c.axis * core::dot(at.x, c.axis), beside = at.y - c.axis * core::dot(at.y, c.axis);
    c.s = core::normalize(core::length(along) > 0.3f * core::length(at.x) ? along : beside);
    c.t = core::cross(c.axis, c.s);
    float nearest = 0, farthest = 0, spread = 0;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) != 0 ? half.x : -half.x, (i & 2) != 0 ? half.y : -half.y, (i & 4) != 0 ? half.z : -half.z};
        const Vec3 p = at.direction(corner);
        const float ahead = core::dot(p, c.axis), w = away + ahead;
        if (w <= 0) return false;
        nearest = std::min(nearest, ahead);
        farthest = std::max(farthest, ahead);
        spread = std::max({spread, std::abs(core::dot(p, c.s)) / w, std::abs(core::dot(p, c.t)) / w});
    }
    c.object_spread = spread;
    c.spread = spread / kInner;
    c.start = nearest;
    c.depth = std::max(farthest - nearest, 0.01f);
    return true;
}

// Large ones first; squares of halved sizes then fill the map without a gap, along a curve that keeps to its corner.
void Shadows::place(std::uint32_t largest, std::uint32_t map_size)
{
    const std::uint32_t room = (map_size / kSmallest) * (map_size / kSmallest);
    for (std::uint32_t top = largest;; top /= 2) {
        std::uint32_t used = 0;
        for (Cell &c : cells_) {
            const std::uint32_t wanted = c.plan->seen > 0.2f ? top : c.plan->seen > 0.08f ? top / 2 : top / 4;
            c.size = std::max(c.lamp < 0 ? wanted : wanted / 2, kSmallest);
            used += (c.size / kSmallest) * (c.size / kSmallest);
        }
        if (used <= room || top <= kSmallest) break;
    }
    std::stable_sort(cells_.begin(), cells_.end(), [](const Cell &a, const Cell &b) { return a.size > b.size; });
    std::uint32_t at = 0;
    for (Cell &c : cells_) {
        if (at >= room) {
            cells_.resize(static_cast<std::size_t>(&c - cells_.data()));
            break;
        }
        c.x = every_second_bit(at) * kSmallest;
        c.y = every_second_bit(at >> 1) * kSmallest;
        at += (c.size / kSmallest) * (c.size / kSmallest);
    }
}

core::Result<bool> Shadows::cast(DrawnFrame &frame, Commands &commands, const Step &step, float fraction, double seconds, Quality quality, float softness)
{
    softness_ = std::max(softness, 0.0f);
    half_reads_ = quality == Quality::low;
    cells_.clear();
    if (quality == Quality::off) return true;
    fraction_ = fraction;
    for (const ShadowPlan &p : step.shadows) {
        if (Cell c; p.shadow.strength > 0 && aim(p, p.shadow.light, fraction, c)) cells_.push_back(c);
        for (std::uint32_t i = 0; i < std::min<std::size_t>(p.shadow.lamp_count, p.shadow.lamps.size()) && p.seen > kLampSeen; ++i)
            if (Cell c; p.shadow.lamps[i].part > 0 && aim(p, p.shadow.lamps[i].position, fraction, c)) {
                c.lamp = static_cast<int>(i);
                cells_.push_back(c);
            }
    }
    return draw(frame, commands, step, seconds, quality == Quality::high ? 512 : 256);
}

core::Result<bool> Shadows::cast_side_mirrors(DrawnFrame &frame, Commands &commands, const Step &step, float fraction, double seconds, float softness)
{
    softness_ = std::max(softness, 0.0f);
    cells_.clear();
    fraction_ = fraction;
    for (const SideMirrorPlan &m : step.side_mirrors)
        if (Cell c; aim(m.cast, m.cast.shadow.light, fraction, c)) cells_.push_back(c);
    return draw(frame, commands, step, seconds, kSmallest);
}

std::vector<SideMirrorPair> Shadows::pair_records(const Step &step) const
{
    std::vector<SideMirrorPair> out(step.side_mirror_pairs + 1);
    for (const SideMirrorPlan &m : step.side_mirrors) {
        const auto c = std::find_if(cells_.begin(), cells_.end(), [&](const Cell &cell) { return cell.plan == &m.cast; });
        if (c == cells_.end()) continue;                // it stays without strength
        const float map = static_cast<float>(map_->info().width), size = static_cast<float>(c->size), half = c->spread * c->away, texels = size / (2 * half);
        SideMirrorRecord &r = out[m.pair][m.side];
        r.across = core::vec4(c->s, 0.5f / half);
        r.down = core::vec4(c->t, 0.5f / half);
        r.along = core::vec4(c->axis, c->start);
        r.middle = core::vec4(c->middle, std::clamp(m.cast.shadow.strength, 0.0f, 1.0f));
        r.cell = {static_cast<float>(c->x) / map, static_cast<float>(c->y) / map, size / map, static_cast<float>(kLevels - 1)};
        r.look = {c->depth, kSoftRise * softness_ * texels, std::max(kSoftMost * softness_ * texels, 1.0f), 0};
    }
    return out;
}

core::Result<bool> Shadows::draw(DrawnFrame &frame, Commands &commands, const Step &step, double seconds, std::uint32_t largest)
{
    if (cells_.empty()) return true;
    const std::uint32_t size = std::max(largest * 4, 1024u);
    const ImageInfo info{.format = Format::rg16f, .width = size, .height = size, .levels = kLevels,
                         .use = ImageUse::drawn_into | ImageUse::sampled | ImageUse::copied_from | ImageUse::copied_to};
    if (!map_ || map_->info() != info) {
        auto made = memory_.image(info);
        if (!made) {
            cells_.clear();
            return core::Error{made.error()};
        }
        map_ = *made;
    }
    frame.keep(map_);
    place(largest, size);
    std::uint32_t right = 0, bottom = 0;
    for (const Cell &c : cells_) {
        right = std::max(right, c.x + c.size);
        bottom = std::max(bottom, c.y + c.size);
    }
    // The smallest level is read up to a texel past a cell's edge: what lies there is made empty too, or it is whatever the memory held.
    constexpr std::uint32_t kPast = 2u << (kLevels - 1);
    right = std::min(right + kPast, size), bottom = std::min(bottom + kPast, size);

    struct CastRecord {                                 // shadow_cast.glsl
        Mat4 to_cell;
        float opacity, cut;                             // cut: over the instance's own share of the alpha
        std::uint32_t texture, first_vertex;
    };
    static_assert(sizeof(CastRecord) == 80);
    struct CastRow {                                    // of one cell, drawn alike
        const Cell *cell = nullptr;
        Pipe pipe = Pipe::shadow_cast;
        std::uint32_t chunk = 0, window = 0;
        std::uint32_t first = 0, count = 0;             // of `casts`
    };
    std::vector<CastRecord> casts;
    std::vector<const ShadowPlan::Caster *> parts;      // by cast
    std::vector<CastRow> rows;
    GatherList list;
    for (const Cell &c : cells_) {
        for (const ShadowPlan::Caster &part : c.plan->casters) {
            if (part.cut > 0 && part.place.tint.w <= 0) continue;
            if (part.opacity < 1 && c.lamp >= 0) continue;                          // glass takes too little of a lamp's light to see
            const core::Affine at = place_of(part.place, fraction_, seconds, step.scene_seconds - step.previous_scene_seconds, {});
            const Vec3 from = at.origin - c.middle;
            auto row = [&](Vec3 v, float scale, float more) { return Vec4{core::dot(at.x, v) * scale, core::dot(at.y, v) * scale, core::dot(at.z, v) * scale, core::dot(from, v) * scale + more}; };
            const Vec4 x = row(c.s, 1 / c.spread, 0), y = row(c.t, 1 / c.spread, 0), z = row(c.axis, 1 / c.depth, -c.start / c.depth), w = row(c.axis, 1, c.away);
            const Pipe pipe = part.cut > 0 ? Pipe::shadow_cast_cut : Pipe::shadow_cast;
            if (rows.empty() || rows.back().cell != &c || rows.back().pipe != pipe || rows.back().chunk != part.chunk || rows.back().window != part.window ||
                rows.back().count == kDrawsOfARow) {
                rows.push_back({&c, pipe, part.chunk, part.window, static_cast<std::uint32_t>(casts.size()), 0});
                list.begin_row();
            }
            list.add(part.first_index, part.index_count, rows.back().count++, part.chunk);
            casts.push_back({{{x.x, y.x, z.x, w.x}, {x.y, y.y, z.y, w.y}, {x.z, y.z, z.z, w.z}, {x.w, y.w, z.w, w.w}},
                             part.opacity, part.cut > 0 ? part.cut / part.place.tint.w : 0, part.texture, static_cast<std::uint32_t>(part.first_vertex)});
            parts.push_back(&part);
        }
    }
    Slice records;
    if (merges_draws_) {
        records = frame.memory.put(std::span<const CastRecord>(casts));
        const GatherJob job = GatherJob::of(frame, list, merged_);
        if (!records.buffer) return core::Error{"no memory for the shadows"};
        if (const auto done = gather(memory_, frame, commands, step.shelf->chunks, {&job, 1}); !done) return done;
    }

    commands.use(*map_, Use::color_target, true);
    const ColorTarget target{.image = map_.get(), .clear = true};
    commands.begin_pass({.colors = {&target, 1}, .extent = {right, bottom}});
    Pipe pipe = Pipe::count;
    std::uint32_t bound = 0xffffffffu;
    const Cell *cell = nullptr;
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const CastRow &row = rows[r];
        if (row.cell != cell) {
            cell = row.cell;
            commands.view(static_cast<float>(cell->x), static_cast<float>(cell->y), static_cast<float>(cell->size), static_cast<float>(cell->size));
            commands.clip(static_cast<std::int32_t>(cell->x), static_cast<std::int32_t>(cell->y), cell->size, cell->size);
        }
        if (row.pipe != pipe) commands.bind(pipe = row.pipe);
        if (row.pipe == Pipe::shadow_cast_cut) commands.bind(cell->plan->windows[row.window]);
        const Buffer *const vertices = step.shelf->chunks[row.chunk].vertices.get();
        if (merges_draws_) {
            if (list.rows()[r].index_count == 0) continue;
            const BufferPlace buffers[] = {{vertices, 0}, records.place()};
            commands.vertices(buffers);
            commands.indices({merged_.get(), 0}, true);
            commands.constants(row.first);
            commands.draw_indexed(list.rows()[r].index_count, list.rows()[r].first_index);
            continue;
        }
        if (row.chunk != bound) {
            commands.vertices({vertices, 0});
            commands.indices({step.shelf->chunks[row.chunk].indices.get(), 0}, true);
            bound = row.chunk;
        }
        for (std::uint32_t i = row.first; i < row.first + row.count; ++i) {
            commands.constants(casts[i]);
            commands.draw_indexed(parts[i]->index_count, parts[i]->first_index, parts[i]->first_vertex);
        }
    }
    commands.end_pass();

    // its smaller levels: the outline, softer and softer
    commands.smaller_levels(*map_, {right, bottom});
    return true;
}

void Shadows::lay(DrawnFrame &frame, Commands &commands, const ViewMath &view, Image &depth, float shown, std::uint8_t here) const
{
    if (cells_.empty()) return;
    const float map = static_cast<float>(map_->info().width);
    std::vector<Vec4> corners;
    std::vector<ShadowRecord> records;
    const std::vector<std::uint16_t> indices = box_indices(view.tan_x < 0);
    const Vec3 eye = view.camera.position;
    for (const Cell &c : cells_) {
        const Shadow &s = c.plan->shadow;
        if (c.lamp >= 0 || (s.views & here) == 0) continue;
        const Vec3 from = eye - c.middle;
        auto row = [&](Vec3 v) { return row_along(view, depth.extent(), v, from); };
        ShadowRecord r;
        r.row0 = row(c.s), r.row1 = row(c.t), r.row2 = row(c.axis);
        r.row3 = {0, 0, view.depth_line.x, view.depth_line.y};
        const float size = static_cast<float>(c.size), reach = std::max(s.reach, c.start + c.depth);
        r.cell = {static_cast<float>(c.x) / map, static_cast<float>(c.y) / map, size / map, 0.5f / c.spread};
        r.depth = {c.start, c.depth, reach, c.away};
        const float texels = size / (2 * c.spread * c.away);                            // a metre
        r.look = {std::clamp(s.strength, 0.0f, 1.0f), s.softens ? kSoftRise * softness_ * texels : 0, std::max(kSoftMost * softness_ * texels, 1.0f), static_cast<float>(half_reads_ ? 1 - static_cast<int>(kLevels) : static_cast<int>(kLevels) - 1)};
        records.push_back(r);
        const float side = std::min(c.spread, c.object_spread + 0.15f / c.away);
        for (int i = 0; i < 8; ++i) {
            const float along = (i & 4) != 0 ? reach : c.start, wide = (c.away + along) * side;
            const Vec3 p = c.axis * along + c.s * ((i & 1) != 0 ? wide : -wide) + c.t * ((i & 2) != 0 ? wide : -wide) - from;
            corners.push_back(view.to_clip * core::vec4(p, 1));
        }
    }
    lay_lamps(frame, commands, view, depth, shown, here);
    if (records.empty()) return;
    const Slice vertices = frame.memory.put(std::span<const Vec4>(corners)), index = frame.memory.put(std::span<const std::uint16_t>(indices)),
                record = frame.memory.put(std::span<const ShadowRecord>(records));
    if (!vertices.buffer || !index.buffer || !record.buffer) return;
    commands.bind(Pipe::shadow_box);
    commands.bind(frame.set(SetKind::screen, {Bound::sampled(0, depth, Filter::nearest), Bound::sampled(1, *map_, Filter::linear)}));
    const BufferPlace buffers[] = {vertices.place(), record.place()};
    commands.vertices(buffers);
    commands.indices(index.place(), false);
    commands.depth(true, false);
    commands.stencil(true, 0);          // on no car
    for (std::uint32_t i = 0; i < records.size(); ++i) commands.draw_indexed(36, 0, static_cast<std::int32_t>(i * 8), i);
}

void Shadows::lay_lamps(DrawnFrame &frame, Commands &commands, const ViewMath &view, Image &depth, float shown, std::uint8_t here) const
{
    // here, not in any view: a car may be close to one player and far from the other
    const auto seen_here = [&](const Cell &c) { return shown * world::seen_size(view.camera, c.middle, core::length(c.plan->shadow.bounds.half_size())); };
    std::vector<const ShadowPlan *> plans;
    for (const Cell &c : cells_)
        if (c.lamp >= 0 && (c.plan->shadow.views & here) != 0 && std::find(plans.begin(), plans.end(), c.plan) == plans.end() && seen_here(c) > kLampSeen) plans.push_back(c.plan);
    if (plans.empty()) return;
    const float map = static_cast<float>(map_->info().width);
    const Vec3 eye = view.camera.position;
    std::vector<Vec4> corners;
    std::vector<LampBlock> blocks;
    for (const ShadowPlan *plan : plans) {
        const Shadow &s = plan->shadow;
        const core::Affine at = core::between(s.previous, s.current, fraction_);
        const Vec3 middle = at.point(s.bounds.center()), from = eye - middle;
        auto row = [&](Vec3 v) { return row_along(view, depth.extent(), v, from); };
        LampBlock b{};
        b.row0 = row({1, 0, 0}), b.row1 = row({0, 1, 0}), b.row2 = row({0, 0, 1});
        b.row3 = {0, 0, view.depth_line.x, view.depth_line.y};
        // the space their shadows fall in: along the object, from its top down to the road wherever that lies
        const float flat = std::hypot(at.x.x, at.x.y);
        const Vec3 ax = flat > 1e-3f ? Vec3{at.x.x / flat, at.x.y / flat, 0} : Vec3{1, 0, 0}, ay{-ax.y, ax.x, 0};
        const float floor = -(core::length(s.bounds.half_size()) + kLampFloor);         // of the lowest it can hang, from the middle
        Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
        std::uint32_t count = 0;
        float seen = 0;
        for (const Cell &c : cells_) {
            if (c.plan != plan || c.lamp < 0) continue;
            const ShadowLamp &lamp = s.lamps[static_cast<std::size_t>(c.lamp)];
            seen = seen_here(c);
            const Vec3 place = c.axis * -c.away;
            LampBlock::Lamp &l = b.lamps[count++];
            l.place = core::vec4(place, lamp.part);
            const Vec3 way{lamp.ends.x, lamp.ends.y, lamp.ends.z};
            l.ends = core::vec4(way, lamp.ends.w - core::dot(way, middle));
            l.across = core::vec4(c.s, c.spread);
            l.cell = {static_cast<float>(c.x) / map, static_cast<float>(c.y) / map, static_cast<float>(c.size) / map, static_cast<float>(c.size)};
            const float start = c.away + c.start;
            l.along = {start, c.depth, 0, 0};
            const float side = std::min(c.spread, c.object_spread + 0.3f / start), far = start + c.depth + kLampReach;
            for (int i = 0; i < 8; ++i) {
                const Vec3 ray = c.axis + c.s * ((i & 1) != 0 ? side : -side) + c.t * ((i & 2) != 0 ? side : -side);
                float along = (i & 4) != 0 ? far : start;
                if (ray.z < -1e-3f) along = std::max(std::min(along, (floor - place.z) / ray.z), start);
                const Vec3 p = place + ray * along, q{core::dot(p, ax), core::dot(p, ay), p.z};
                low = {std::min(low.x, q.x), std::min(low.y, q.y), std::min(low.z, q.z)};
                high = {std::max(high.x, q.x), std::max(high.y, q.y), std::max(high.z, q.z)};
            }
        }
        const float well = std::clamp((seen - kLampSeen) / (kLampSeenWell - kLampSeen), 0.0f, 1.0f);
        b.head = {static_cast<float>(count), std::clamp(s.roofed, 0.0f, 1.0f) * well, softness_, static_cast<float>(kLevels - 1)};
        b.eye = core::vec4(from, 0);
        blocks.push_back(b);
        for (int i = 0; i < 8; ++i) {
            const Vec3 q{(i & 1) != 0 ? high.x : low.x, (i & 2) != 0 ? high.y : low.y, (i & 4) != 0 ? high.z : low.z};
            corners.push_back(view.to_clip * core::vec4(ax * q.x + ay * q.y + Vec3{0, 0, q.z} - from, 1));
        }
    }
    const std::vector<std::uint16_t> indices = box_indices(view.tan_x < 0);
    const Slice vertices = frame.memory.put(std::span<const Vec4>(corners)), index = frame.memory.put(std::span<const std::uint16_t>(indices)),
                block = frame.memory.put(std::span<const LampBlock>(blocks));
    if (!vertices.buffer || !index.buffer || !block.buffer) return;
    commands.bind(Pipe::shadow_lamps);
    commands.bind(frame.set(SetKind::lamps, {Bound::sampled(0, depth, Filter::nearest), Bound::sampled(1, *map_, Filter::linear), Bound::storage(2, block)}));
    commands.vertices(vertices.place());
    commands.indices(index.place(), false);
    commands.depth(true, false);
    commands.stencil(true, 0);          // on no car
    for (std::uint32_t i = 0; i < plans.size(); ++i) commands.draw_indexed(36, 0, static_cast<std::int32_t>(i * 8), i);
}

} // namespace render
