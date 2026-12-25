#include "render/gather.h"

#include <algorithm>
#include <array>

#include "render/card/memory.h"

namespace render {
namespace {
constexpr std::uint32_t kChunksAtOnce = 4, kNothing = ~std::uint32_t{0};                   // gather.comp
}

void GatherList::add(std::uint32_t first_index, std::uint32_t index_count, std::uint32_t draw, std::uint32_t chunk)
{
    if (index_count < 3) return;
    const std::uint32_t record = static_cast<std::uint32_t>(records_.size());
    records_.push_back({triangles_, first_index, draw, chunk});
    triangles_ += index_count / 3;
    rows_.back().index_count += index_count / 3 * 3;
    while (blocks_.size() * 64 < triangles_) blocks_.push_back(record);
}

GatherJob GatherJob::of(DrawnFrame &frame, const GatherList &list, std::shared_ptr<Buffer> &to)
{
    std::vector<GatherRecord> records = list.records_;
    records.push_back({list.triangles_, 0, 0, kNothing});
    records.push_back({kNothing, 0, 0, kNothing});
    const Slice r = frame.memory.put(std::span<const GatherRecord>(records)), b = frame.memory.put(std::span<const std::uint32_t>(list.blocks_));
    if (!r.buffer || !b.buffer) return {};
    return {.records = r.place(), .blocks = b.place(), .record_bytes = r.bytes.size(), .block_bytes = b.bytes.size(), .triangles = list.triangles_, .to = &to};
}

core::Result<bool> ensure(Memory &memory, DrawnFrame &frame, std::shared_ptr<Buffer> &slot, std::uint64_t size, std::uint32_t use)
{
    if (!slot || slot->size() < size) {
        auto made = memory.buffer(std::max<std::uint64_t>((size * 3 / 2 + 255) / 256 * 256, 65536), use, MemoryKind::card);
        if (!made) return core::Error{made.error()};
        slot = *made;
    }
    frame.keep(slot);
    return true;
}

core::Result<bool> gather(Memory &memory, DrawnFrame &frame, Commands &commands, const std::vector<Chunk> &chunks, std::span<const GatherJob> jobs)
{
    bool bound = false;
    for (const GatherJob &job : jobs) {
        if (job.triangles == 0 || !job.to || chunks.empty()) continue;
        if (const auto ready = ensure(memory, frame, *job.to, std::uint64_t{job.triangles} * 3 * 4, BufferUse::storage | BufferUse::indices); !ready) return ready;
        if (!bound) {
            commands.wait(Wait::any_to_compute);
            commands.bind(ComputePipe::gather);
            bound = true;
        }
        for (std::uint32_t first = 0; first < chunks.size(); first += kChunksAtOnce) {
            std::array<Bound, 3 + kChunksAtOnce> entries{Bound::storage(0, *job.records.buffer, job.records.at, job.record_bytes),
                                                         Bound::storage(1, *job.blocks.buffer, job.blocks.at, job.block_bytes), Bound::storage(2, **job.to)};
            for (std::uint32_t i = 0; i < kChunksAtOnce; ++i)
                entries[3 + i] = Bound::storage(3 + i, *chunks[std::min<std::size_t>(first + i, chunks.size() - 1)].indices);
            commands.bind(frame.set(SetKind::gather, entries));
            commands.constants(first);
            if (job.groups.buffer) commands.dispatch_told(job.groups);
            else commands.dispatch((job.triangles + 63) / 64);
        }
    }
    if (bound) commands.wait(Wait::compute_to_draw);
    return true;
}

} // namespace render
