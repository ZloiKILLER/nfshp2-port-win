#include "import/world/chunk_index.h"

namespace disc {
namespace {

constexpr std::uint32_t kSolidList = 0x80034000;

} // namespace

core::Result<ChunkIndex> ChunkIndex::of(std::span<const std::byte> file)
{
    ChunkIndex index;
    bool good = true;
    std::function<void(const Chunk &)> take = [&](const Chunk &chunk) {
        index.chunks_[chunk.id].push_back(chunk);
        if (chunk.has_chunks() && chunk.id != kSolidList) good = each_chunk(chunk, take) && good;
    };
    good = each_chunk(file, take) && good;
    if (!good) return core::Error{"the sizes of its chunks do not add up"};
    return index;
}

const std::vector<Chunk> &ChunkIndex::all(std::uint32_t id) const
{
    static const std::vector<Chunk> none;
    const auto at = chunks_.find(id);
    return at == chunks_.end() ? none : at->second;
}

const Chunk *ChunkIndex::first(std::uint32_t id) const
{
    const std::vector<Chunk> &list = all(id);
    return list.empty() ? nullptr : &list.front();
}

} // namespace disc
