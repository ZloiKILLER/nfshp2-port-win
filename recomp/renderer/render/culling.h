// Which of a view's candidates are drawn: worked out on the card (shaders/cull*.comp) or, by the same rules but for what other things
// hide, on the processor. Either way the result is a row of draw commands a bucket and a record a draw; or, where the card likes few
// draws, one list of triangles a bucket (render/gather.h).
#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/jobs.h"
#include "render/card/card.h"
#include "render/gather.h"
#include "render/step.h"
#include "render/view_math.h"

namespace render {

enum class CullMode : std::uint32_t { frame, seen_before, the_rest };    // cull.comp

struct CullJob {
    const Step *step = nullptr;
    const ViewPlan *plan = nullptr;
    CullView view;
    std::span<const ObjectRecord> movers;               // from the eye
    std::uint32_t count = 0;            // of candidates, from the first
    CullMode mode = CullMode::frame;
    Buffer *seen = nullptr;             // modes seen_before and the_rest
    Image *pyramid = nullptr;           // the_rest
    std::size_t place = 0;              // the results' own: two jobs of one picture need two
};

struct CulledDraws {
    BufferPlace commands, counts, records;              // no counts: `known` has them
    std::vector<std::uint32_t> known;   // by bucket
    BufferPlace merged;                 // indices, if draws are merged: `commands` has one for each bucket then, or `rows` says what is whose
    std::vector<MergedRow> rows;        // by bucket
};

class Culling {
public:
    Culling(Card &card, core::JobPool *jobs) : memory_(card.memory()), traits_(card.traits()), jobs_(jobs) {}

    core::Result<std::vector<CulledDraws>> on_the_card(DrawnFrame &frame, Commands &commands, std::span<const CullJob> jobs, std::span<const Vec2> slides, Image &nothing);
    core::Result<std::vector<CulledDraws>> on_the_processor(DrawnFrame &frame, Commands &commands, std::span<const CullJob> jobs, std::span<const Vec2> slides, Told &told);

private:
    struct Results {                    // of a job: one buffer for all, or, where a buffer cannot be read and written at once, many
        std::shared_ptr<Buffer> all, marks, groups, commands, records, gathers, blocks, merged;
    };
    void make_places(std::span<const CullJob> jobs);
    core::Result<bool> make_room(DrawnFrame &frame, const CullJob &job, CulledDraws &out, std::vector<Bound> &bound);
    core::Result<bool> make_room_merged(DrawnFrame &frame, const CullJob &job, CulledDraws &out, std::vector<Bound> &bound, GatherJob &gathered);
    CulledDraws one_on_the_processor(DrawnFrame &frame, const CullJob &job, std::span<const Vec2> slides, Told &told, GatherList &list) const;

    Memory &memory_;
    CardTraits traits_;
    core::JobPool *jobs_;
    std::vector<Results> results_;      // by CullJob::place
};

// The rule itself, for tests: is any of the box, moved by `object`, in the view and may a triangle of it face the eye?
bool in_the_frame(const CullView &view, const ObjectRecord &object, const SubmeshRecord &submesh);

} // namespace render
