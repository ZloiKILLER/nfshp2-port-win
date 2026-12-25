// Draws the surfaces of one view: buckets of culled draws, and the see-through things among them in their order.
#pragma once
#include <span>

#include "render/card/commands.h"
#include "render/culling.h"
#include "render/step.h"

namespace render {

class SurfaceDraws {
public:
    SurfaceDraws(const Step &step, const Buffer *skinned, Commands &commands) : step_(step), skinned_(skinned), commands_(commands) {}

    // For all draws after; also after other pipelines were bound in between. writes_depth: whether the pass lets them, PassInfo::writes_depth.
    void look_from(const Set &view, bool writes_depth = true);
    void draw(const ViewPlan &plan, Part part, const CulledDraws &culled);
    void draw(const ViewPlan &plan, std::span<const Run> runs, const CulledDraws &culled, bool soft_particles);
    void solid_effects(const ViewPlan &plan);
    void particles(const ViewPlan &plan, const Run &run, Pipe pipe);
    void sun(const Slice &records, std::span<const Row> rows);

private:
    void bucket(const Bucket &b, std::size_t index, const CulledDraws &culled);
    void ribbon(const Run &run, Pipe pipe);
    void state(Pipe pipe, bool tests_depth, bool writes_depth, std::uint8_t stencil);

    const Step &step_;
    const Buffer *skinned_;
    Commands &commands_;
    bool fresh_ = true;                 // nothing is known of what is bound
    bool may_write_ = true;
    Pipe pipe_ = Pipe::count;
    bool tests_ = false, writes_ = false;
    int stencil_ = -1;
    std::uint32_t vertices_ = 0, indices_ = 0;
    BufferPlace records_;
    bool buffers_known_ = false;
};

} // namespace render
