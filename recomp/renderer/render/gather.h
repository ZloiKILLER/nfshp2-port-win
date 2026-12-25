// Many draws made one, for a card that small draws cost much (CardTraits::merges_draws): a shader copies the triangles of a whole row of
// draws into one list of indices, each index telling its vertex and its draw (shaders/gather.comp, mesh_words.glsl), and the row is drawn
// at once, in the order it had. This says which triangles go where.
#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "render/card/frame.h"
#include "render/card/geometry_store.h"

namespace render {

struct GatherRecord {                   // gather.comp
    std::uint32_t first_triangle = 0, first_index = 0;                  // of the merged list; of the draw's own chunk
    std::uint32_t draw = 0, chunk = 0;                                  // which one of its row; where its indices lie
};

struct MergedRow {                      // of the merged list
    std::uint32_t first_index = 0, index_count = 0;
};

// A list the processor makes, row by row.
class GatherList {
public:
    void begin_row() { rows_.push_back({triangles_ * 3, 0}); }
    void add(std::uint32_t first_index, std::uint32_t index_count, std::uint32_t draw, std::uint32_t chunk);
    std::uint32_t triangles() const { return triangles_; }
    const std::vector<MergedRow> &rows() const { return rows_; }

private:
    friend struct GatherJob;
    std::vector<GatherRecord> records_;
    std::vector<std::uint32_t> blocks_; // which record each 64th triangle belongs to
    std::vector<MergedRow> rows_;
    std::uint32_t triangles_ = 0;
};

struct GatherJob {
    BufferPlace records, blocks;
    std::uint64_t record_bytes = 0, block_bytes = 0;
    std::uint32_t triangles = 0;        // at most
    BufferPlace groups;                 // how many groups there is work for, if a shader made the list; else it goes by `triangles`
    std::shared_ptr<Buffer> *to = nullptr;              // the merged list: made here, larger if it must be

    static GatherJob of(DrawnFrame &frame, const GatherList &list, std::shared_ptr<Buffer> &to);
};

// Outside a pass; after it the lists can be drawn.
core::Result<bool> gather(Memory &memory, DrawnFrame &frame, Commands &commands, const std::vector<Chunk> &chunks, std::span<const GatherJob> jobs);

// A buffer of at least that size in `slot`; a smaller one goes when the pictures that use it are done.
core::Result<bool> ensure(Memory &memory, DrawnFrame &frame, std::shared_ptr<Buffer> &slot, std::uint64_t size, std::uint32_t use);

} // namespace render
