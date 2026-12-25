// Vertices and indices of all meshes, in a few large pairs of buffers: draws of one pair need no rebinding. Any thread.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "render/card/memory.h"
#include "render/card/range_allocator.h"
#include "render/card/uploader.h"

namespace render {

struct Chunk {
    std::shared_ptr<Buffer> vertices;
    std::shared_ptr<Buffer> indices;
};

struct GeometryPlace {
    std::uint32_t chunk = 0;
    std::uint32_t first_vertex = 0, vertex_count = 0;
    std::uint32_t first_index = 0, index_count = 0;
};

class GeometryStore {
public:
    GeometryStore(Memory &memory, std::uint32_t vertex_size) : memory_(memory), vertex_size_(vertex_size) {}

    core::Result<GeometryPlace> add(Uploader &load, std::span<const std::byte> vertices, std::span<const std::uint32_t> indices);
    core::Result<GeometryPlace> reserve(std::uint32_t vertices, std::uint32_t indices);        // nothing written yet
    void remove(const GeometryPlace &place);            // no picture being drawn may use it any more

    std::vector<Chunk> chunks() const;

private:
    struct Room {
        Chunk buffers;
        RangeAllocator vertices, indices;               // counted in vertices and in indices
    };
    Memory &memory_;
    std::uint32_t vertex_size_;
    mutable std::mutex lock_;
    std::vector<Room> rooms_;
};

} // namespace render
