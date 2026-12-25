// Where in a track's file each kind of chunk lies. The models' lists are not looked into: read_solids of import/common does that.
#pragma once
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/result.h"
#include "import/common/chunks.h"

namespace disc {

class ChunkIndex {
public:
    // The chunks point into `file`: it has to outlive them.
    static core::Result<ChunkIndex> of(std::span<const std::byte> file);

    const std::vector<Chunk> &all(std::uint32_t id) const;             // in file order
    const Chunk *first(std::uint32_t id) const;                        // null if there is none

private:
    std::unordered_map<std::uint32_t, std::vector<Chunk>> chunks_;
};

} // namespace disc
