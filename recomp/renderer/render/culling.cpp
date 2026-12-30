#include "render/culling.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <tuple>

#include "core/bytes.h"
#include "render/diagnostics.h"

namespace render {
namespace {

std::uint64_t aligned(std::uint64_t size) { return (size + 255) / 256 * 256; }

ObjectRecord object_of(const CullJob &job, std::span<const ObjectRecord> fixed, const Candidate &c)
{
    if ((c.object & kMoving) != 0) return job.movers[c.object & ~kMoving];
    ObjectRecord o = fixed[c.object];
    o.row0.w -= job.view.eye.x;
    o.row1.w -= job.view.eye.y;
    o.row2.w -= job.view.eye.z;
    if ((c.flags & kRaised) != 0) o.row2.w += world::kRaisedInReflection;
    if ((c.flags & kFacesCamera) != 0) {
        Vec2 away{o.row0.w, o.row1.w};
        away = away * (1 / std::max(core::length(away), 1e-6f));
        o.row0 = {away.x, -away.y, 0, o.row0.w};
        o.row1 = {away.y, away.x, 0, o.row1.w};
        o.row2 = {0, 0, 1, o.row2.w};
    }
    return o;
}

const SubmeshRecord &submesh_of(const CullJob &job, std::span<const SubmeshRecord> fixed, const Candidate &c)
{
    return (c.submesh & kMoving) != 0 ? job.step->skinned_submeshes[c.submesh & ~kMoving] : fixed[c.submesh];
}

DrawRecord draw_record(const Candidate &c, const ObjectRecord &o, std::span<const Vec2> slides)         // as cull_emit.comp
{
    const std::uint32_t cut = c.flags >> kCutShift & 0xffu;
    const float layer = static_cast<float>(c.flags >> kLayerShift & 3u) + static_cast<float>(c.flags >> kRankShift) * kRankStep;
    const Vec2 slide = slides[c.flags >> kSlideShift & (kMostSlides - 1)];
    return {o.row0, o.row1, o.row2, o.tint, {slide.x, slide.y, cut == 0 ? 0.0f : (static_cast<float>(cut) - 0.25f) / 255.0f, layer},
            c.textures, c.light, c.surface, c.flags & 0xffu};
}

} // namespace

bool in_the_frame(const CullView &view, const ObjectRecord &o, const SubmeshRecord &s)
{
    const Vec4 middle{s.center.x, s.center.y, s.center.z, 1};
    const Vec3 center{core::dot(o.row0, middle), core::dot(o.row1, middle), core::dot(o.row2, middle)};
    const Vec3 half_x = Vec3{o.row0.x, o.row1.x, o.row2.x} * s.half_size.x, half_y = Vec3{o.row0.y, o.row1.y, o.row2.y} * s.half_size.y,
               half_z = Vec3{o.row0.z, o.row1.z, o.row2.z} * s.half_size.z;
    for (const Vec4 &p : view.planes) {
        const Vec3 n = core::xyz(p);
        if (core::dot(n, center) + p.w < -(std::abs(core::dot(n, half_x)) + std::abs(core::dot(n, half_y)) + std::abs(core::dot(n, half_z)))) return false;
    }
    if (s.half_size.w < 1) {
        const Vec3 cone = core::xyz(s.cone);
        const Vec3 axis = core::normalize({core::dot(core::xyz(o.row0), cone), core::dot(core::xyz(o.row1), cone), core::dot(core::xyz(o.row2), cone)});
        const float radius = core::length(half_x) + core::length(half_y) + core::length(half_z);
        if (core::dot(center, axis) - radius > s.half_size.w * (core::length(center) + radius)) return false;
    }
    return true;
}

void Culling::make_places(std::span<const CullJob> jobs)
{
    for (const CullJob &job : jobs) results_.resize(std::max(results_.size(), job.place + 1));
}

core::Result<bool> Culling::make_room(DrawnFrame &frame, const CullJob &job, CulledDraws &d, std::vector<Bound> &bound)
{
    const std::uint64_t commands_size = aligned(std::uint64_t{job.count} * sizeof(DrawCommand)), records_size = aligned(std::uint64_t{job.count} * sizeof(DrawRecord)),
                       counts_size = aligned(job.plan->buckets.size() * 4), marks_size = aligned((std::uint64_t{job.count + 31} / 32 * 2 + 1) * 4);
    std::shared_ptr<Buffer> &to = results_[job.place].all;
    if (const auto ready = ensure(memory_, frame, to, commands_size + records_size + counts_size + marks_size,
                                  BufferUse::storage | BufferUse::draw_commands | BufferUse::vertices | BufferUse::copied_to); !ready) return ready;
    d.commands = {to.get(), 0};
    d.records = {to.get(), commands_size};
    const std::uint64_t counts_at = commands_size + records_size, marks_at = counts_at + counts_size;
    // without a number all commands are drawn, those nobody wrote being empty
    if (traits_.counts_draws && !(traits_.empties_rest && diagnostics().misread_counts)) d.counts = {to.get(), counts_at};
    else for (const Bucket &b : job.plan->buckets) d.known.push_back(b.count);
    bound.push_back(Bound::storage(6, *to, marks_at, marks_size));
    bound.push_back(Bound::storage(8, *to, counts_at, counts_size));
    bound.push_back(Bound::storage(9, *to, 0, commands_size));
    bound.push_back(Bound::storage(10, *to, commands_size, records_size));
    return true;
}

core::Result<bool> Culling::make_room_merged(DrawnFrame &frame, const CullJob &job, CulledDraws &d, std::vector<Bound> &bound, GatherJob &gathered)
{
    Results &to = results_[job.place];
    const std::uint32_t triangles = job.count == job.plan->world_count ? job.plan->world_triangles : job.plan->triangles;
    const std::uint64_t record_bytes = (std::uint64_t{job.count} + 2) * sizeof(GatherRecord), block_bytes = std::uint64_t{triangles + 63} / 64 * 4 + 4;
    for (const auto &[slot, size, use] : {std::tuple{&to.marks, (std::uint64_t{job.count + 31} / 32 * 4 + 2) * 4, 0u},
                                          std::tuple{&to.groups, std::uint64_t{12}, BufferUse::draw_commands},
                                          std::tuple{&to.commands, std::uint64_t{job.plan->buckets.size()} * sizeof(DrawCommand), BufferUse::draw_commands},
                                          std::tuple{&to.records, std::uint64_t{job.count} * sizeof(DrawRecord), 0u}, std::tuple{&to.gathers, record_bytes, 0u},
                                          std::tuple{&to.blocks, block_bytes, 0u}, std::tuple{&to.merged, std::uint64_t{triangles} * 3 * 4, BufferUse::indices}})
        if (const auto ready = ensure(memory_, frame, *slot, size, BufferUse::storage | use); !ready) return ready;
    d.commands = {to.commands.get(), 0};
    d.records = {to.records.get(), 0};
    d.merged = {to.merged.get(), 0};
    gathered = {.records = {to.gathers.get(), 0}, .blocks = {to.blocks.get(), 0}, .record_bytes = to.gathers->size(), .block_bytes = to.blocks->size(), .triangles = triangles,
                .groups = {to.groups.get(), 0}, .to = &to.merged};
    for (const auto &[binding, buffer] : {std::pair{6u, &to.marks}, std::pair{8u, &to.groups}, std::pair{9u, &to.commands}, std::pair{10u, &to.records}, std::pair{15u, &to.gathers},
                                          std::pair{16u, &to.blocks}})
        bound.push_back(Bound::storage(binding, **buffer));
    return true;
}

core::Result<std::vector<CulledDraws>> Culling::on_the_card(DrawnFrame &frame, Commands &commands, std::span<const CullJob> jobs, std::span<const Vec2> slides, Image &no_picture)
{
    std::vector<CulledDraws> out(jobs.size());
    std::vector<Set> sets(jobs.size());
    std::vector<GatherJob> gathered(jobs.size());
    const Slice slid = frame.memory.put(slides);
    const Slice nothing = frame.memory.take(256);
    const bool merges = traits_.merges_draws;
    make_places(jobs);
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        const CullJob &job = jobs[i];
        if (job.count == 0) continue;
        const Shelf &shelf = *job.step->shelf;
        std::vector<Bound> bound;
        const auto room = merges ? make_room_merged(frame, job, out[i], bound, gathered[i]) : make_room(frame, job, out[i], bound);
        if (!room) return core::Error{room.error()};

        const Slice view = frame.memory.put_one(job.view), movers = frame.memory.put(job.movers);
        const Slice skinned = frame.memory.put(std::span<const SubmeshRecord>(job.step->skinned_submeshes));
        const Slice &some = nothing;
        for (const Bound &b : {Bound::uniform(0, view), Bound::storage(1, job.plan->candidates_on_card), shelf.submeshes ? Bound::storage(2, *shelf.submeshes) : Bound::storage(2, some),
                               shelf.objects ? Bound::storage(3, *shelf.objects) : Bound::storage(3, some), Bound::storage(4, movers),
                               job.seen ? Bound::storage(5, *job.seen) : Bound::storage(5, some), Bound::storage(7, job.plan->buckets_on_card), Bound::storage(11, slid),
                               Bound::storage(13, frame.counted()), Bound::storage(14, skinned), Bound::sampled(12, job.pyramid ? *job.pyramid : no_picture, Filter::nearest)})
            bound.push_back(b);
        sets[i] = frame.set(SetKind::cull, bound);
    }

    if (!merges && !traits_.counts_draws) {
        commands.wait(Wait::any_to_copy);
        for (std::size_t i = 0; i < jobs.size(); ++i)
            if (out[i].commands.buffer) commands.fill(*results_[jobs[i].place].all, 0, aligned(std::uint64_t{jobs[i].count} * sizeof(DrawCommand)), 0);
        commands.wait(Wait::copy_to_any);
    }
    commands.wait(Wait::any_to_compute);
    for (const auto &[pipe, group] : {std::pair{ComputePipe::cull, 32u}, std::pair{ComputePipe::cull_count, 0u}, std::pair{ComputePipe::cull_emit, merges ? 32u : 64u}}) {
        commands.bind(pipe);
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            if (jobs[i].count == 0) continue;
            const std::uint32_t count = jobs[i].count, words = (count + 31) / 32;
            const std::uint32_t range[] = {0, count, static_cast<std::uint32_t>(jobs[i].mode), words};
            commands.bind(sets[i]);
            commands.constants(range);
            commands.dispatch(group == 0 ? (words + 1 + 63) / 64 : (count + group - 1) / group);
        }
        commands.wait(pipe == ComputePipe::cull_emit ? Wait::compute_to_draw : Wait::compute_to_compute);
    }
    if (merges && !jobs.empty())
        if (const auto done = gather(memory_, frame, commands, jobs.front().step->shelf->chunks, gathered); !done) return core::Error{done.error()};
    return out;
}

core::Result<std::vector<CulledDraws>> Culling::on_the_processor(DrawnFrame &frame, Commands &commands, std::span<const CullJob> jobs, std::span<const Vec2> slides, Told &told)
{
    std::vector<CulledDraws> out;
    std::vector<GatherJob> gathered;
    make_places(jobs);
    for (const CullJob &job : jobs) {
        GatherList list;
        out.push_back(one_on_the_processor(frame, job, slides, told, list));
        if (!traits_.merges_draws) continue;
        out.back().rows = list.rows();
        gathered.push_back(GatherJob::of(frame, list, results_[job.place].merged));
    }
    if (gathered.empty()) return out;
    if (const auto done = gather(memory_, frame, commands, jobs.front().step->shelf->chunks, gathered); !done) return core::Error{done.error()};
    for (std::size_t i = 0; i < jobs.size(); ++i)
        if (gathered[i].triangles > 0) out[i].merged = {results_[jobs[i].place].merged.get(), 0};
    return out;
}

CulledDraws Culling::one_on_the_processor(DrawnFrame &frame, const CullJob &job, std::span<const Vec2> slides, Told &told, GatherList &list) const
{
    CulledDraws out;
    const bool merges = traits_.merges_draws;
    out.known.assign(job.plan->buckets.size(), 0);
    if (job.count == 0) return out;
    const std::span<const ObjectRecord> objects = *job.step->shelf->object_records;
    const std::span<const SubmeshRecord> submeshes = *job.step->shelf->submesh_records;
    std::vector<std::uint8_t> shown(job.count);
    auto look = [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i) {
            const Candidate &c = job.plan->candidates[i];
            shown[i] = (c.flags & kAlwaysDrawn) != 0 || in_the_frame(job.view, object_of(job, objects, c), submesh_of(job, submeshes, c));
        }
    };
    if (jobs_ && job.count > 1024) jobs_->parallel_for(job.count, 512, look);
    else look(0, job.count);

    const Slice to = merges ? Slice{} : frame.memory.take(job.count * sizeof(DrawCommand)), records = frame.memory.take(job.count * sizeof(DrawRecord));
    if ((!merges && !to.buffer) || !records.buffer) return out;
    out.commands = to.place();
    out.records = records.place();
    for (std::size_t b = 0; b < job.plan->buckets.size(); ++b) {
        const Bucket &bucket = job.plan->buckets[b];
        std::uint32_t at = bucket.first;
        if (merges) list.begin_row();
        for (std::uint32_t i = bucket.first; i < std::min(bucket.first + bucket.count, job.count); ++i) {
            if (!shown[i]) continue;
            const Candidate &c = job.plan->candidates[i];
            const SubmeshRecord &s = submesh_of(job, submeshes, c);
            DrawRecord record = draw_record(c, object_of(job, objects, c), slides);
            if (merges) {
                record.flags |= static_cast<std::uint32_t>(s.first_vertex) << kFirstVertexShift;
                list.add(s.first_index, s.index_count, at - bucket.first, bucket.index_chunk);
            } else {
                const DrawCommand command{s.index_count, 1, s.first_index, s.first_vertex, at};
                core::write_at(to.bytes, at * sizeof command, command);
            }
            core::write_at(records.bytes, at * sizeof record, record);
            ++at;
            told.triangles += s.index_count / 3;
        }
        out.known[b] = at - bucket.first;
        told.draws += out.known[b];
    }
    return out;
}

} // namespace render
