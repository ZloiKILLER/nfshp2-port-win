#include "render/surface_draws.h"

namespace render {

void SurfaceDraws::look_from(const Set &view, bool writes_depth)
{
    commands_.bind(view);
    may_write_ = writes_depth;
    fresh_ = true;
    buffers_known_ = false;
}

void SurfaceDraws::state(Pipe pipe, bool tests_depth, bool writes_depth, std::uint8_t stencil)
{
    writes_depth = writes_depth && may_write_;
    if (fresh_ || pipe != pipe_) commands_.bind(pipe);
    // a depth is written only while it is tested: what does not look at it passes always
    if (fresh_ || tests_depth != tests_ || writes_depth != writes_) commands_.depth(tests_depth, writes_depth);
    if (fresh_ || stencil != stencil_) commands_.stencil(stencil != 0, stencil);
    fresh_ = false;
    pipe_ = pipe;
    tests_ = tests_depth;
    writes_ = writes_depth;
    stencil_ = stencil;
}

void SurfaceDraws::bucket(const Bucket &b, std::size_t index, const CulledDraws &culled)
{
    const bool merged = culled.merged.buffer;
    if (!merged && (!culled.commands.buffer || (!culled.counts.buffer && culled.known[index] == 0))) return;
    if (merged && !culled.commands.buffer && culled.rows[index].index_count == 0) return;
    state(b.pipe, b.tests_depth, b.writes_depth, b.stencil);
    commands_.bind(b.window);
    if (merged) {
        const BufferPlace buffers[] = {{b.vertex_chunk == kSkinnedVertices ? skinned_ : step_.shelf->chunks[b.vertex_chunk].vertices.get(), 0}, culled.records};
        commands_.vertices(buffers);
        commands_.indices(culled.merged, true);
        commands_.constants(b.first);
        buffers_known_ = false;
        if (culled.commands.buffer) commands_.draw_commands({culled.commands.buffer, culled.commands.at + index * sizeof(DrawCommand)}, 1, {});
        else commands_.draw_indexed(culled.rows[index].index_count, culled.rows[index].first_index);
        return;
    }
    if (!buffers_known_ || vertices_ != b.vertex_chunk || indices_ != b.index_chunk || records_ != culled.records) {
        const BufferPlace buffers[] = {{b.vertex_chunk == kSkinnedVertices ? skinned_ : step_.shelf->chunks[b.vertex_chunk].vertices.get(), 0}, culled.records};
        commands_.vertices(buffers);
        commands_.indices({step_.shelf->chunks[b.index_chunk].indices.get(), 0}, true);
        vertices_ = b.vertex_chunk;
        indices_ = b.index_chunk;
        records_ = culled.records;
        buffers_known_ = true;
    }
    BufferPlace commands = culled.commands, counted = culled.counts;
    commands.at += std::uint64_t{b.first} * sizeof(DrawCommand);
    counted.at += index * 4;
    commands_.draw_commands(commands, counted.buffer ? b.count : culled.known[index], counted);
}

void SurfaceDraws::draw(const ViewPlan &plan, Part part, const CulledDraws &culled)
{
    const std::span<const Bucket> buckets = plan.of(part);
    if (buckets.empty()) return;
    const std::size_t first = static_cast<std::size_t>(buckets.data() - plan.buckets.data());
    for (std::size_t i = 0; i < buckets.size(); ++i) bucket(buckets[i], first + i, culled);
}

void SurfaceDraws::draw(const ViewPlan &plan, std::span<const Run> runs, const CulledDraws &culled, bool soft)
{
    for (const Run &r : runs) {
        switch (r.kind) {
        case Run::Kind::bucket: bucket(plan.buckets[r.first], r.first, culled); break;
        case Run::Kind::particles: particles(plan, r, soft ? Pipe::particle_soft : Pipe::particle); break;
        case Run::Kind::ribbon: ribbon(r, Pipe::ribbon); break;
        }
    }
}

void SurfaceDraws::solid_effects(const ViewPlan &plan)
{
    for (const Run &r : plan.solid_effects) {
        if (r.kind == Run::Kind::ribbon) ribbon(r, Pipe::ribbon_solid);
        else particles(plan, r, Pipe::particle_solid);
    }
}

void SurfaceDraws::ribbon(const Run &r, Pipe pipe)
{
    const bool solid = pipe == Pipe::ribbon_solid;
    state(pipe, true, solid, solid ? kCarStencil : std::uint8_t{0});
    commands_.bind(r.window);
    const BufferPlace buffers[] = {step_.ribbon_vertices.place(), step_.ribbon_records.place()};
    commands_.vertices(buffers);
    commands_.indices(step_.ribbon_indices.place(), true);
    commands_.draw_indexed(r.count, r.first, 0, r.record);
    buffers_known_ = false;
}

void SurfaceDraws::particles(const ViewPlan &plan, const Run &r, Pipe pipe)
{
    const bool solid = pipe == Pipe::particle_solid;
    state(pipe, r.tests_depth && pipe != Pipe::particle_small, solid, solid ? kCarStencil : std::uint8_t{0});
    commands_.bind(r.window);
    commands_.vertices(plan.particles.place());
    commands_.draw(4, r.count, r.first);
    buffers_known_ = false;
}

void SurfaceDraws::sun(const Slice &records, std::span<const Row> rows)
{
    if (rows.empty() || !records.buffer) return;
    state(Pipe::sun, true, false, 0);
    commands_.vertices(records.place());
    for (const Row &r : rows) {
        commands_.bind(r.window);
        commands_.draw(4, r.count, r.first);
    }
    buffers_known_ = false;
}

} // namespace render
