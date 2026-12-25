#include "render/card/geometry_store.h"

#include <algorithm>

namespace render {
namespace {
constexpr std::uint32_t kVertices = 1u << 20;           // of a chunk: 32 MB
constexpr std::uint32_t kIndices = 1u << 22;            // 16 MB
}

core::Result<GeometryPlace> GeometryStore::reserve(std::uint32_t vertices, std::uint32_t indices)
{
    GeometryPlace place;
    place.vertex_count = vertices;
    place.index_count = indices;
    const std::uint64_t vertex_room = std::max(vertices, 1u), index_room = std::max(indices, 1u);
    std::lock_guard hold(lock_);
    for (std::uint32_t i = 0;; ++i) {
        if (i == rooms_.size()) {
            const std::uint32_t v = std::max(kVertices, vertices), n = std::max(kIndices, indices);
            constexpr std::uint32_t kCopied = BufferUse::copied_to | BufferUse::copied_from;
            auto vb = memory_.buffer(std::uint64_t{v} * vertex_size_, BufferUse::vertices | BufferUse::storage | kCopied, MemoryKind::card);
            if (!vb) return core::Error{vb.error()};
            auto ib = memory_.buffer(std::uint64_t{n} * sizeof(std::uint32_t), BufferUse::indices | BufferUse::storage | kCopied, MemoryKind::card);
            if (!ib) return core::Error{ib.error()};
            rooms_.push_back({{*vb, *ib}, RangeAllocator(v), RangeAllocator(n)});
        }
        const auto v = rooms_[i].vertices.take(vertex_room, 1);
        if (!v) continue;
        const auto n = rooms_[i].indices.take(index_room, 1);
        if (!n) {
            rooms_[i].vertices.give_back(*v, vertex_room);
            continue;
        }
        place.chunk = i;
        place.first_vertex = static_cast<std::uint32_t>(*v);
        place.first_index = static_cast<std::uint32_t>(*n);
        return place;
    }
}

core::Result<GeometryPlace> GeometryStore::add(Uploader &load, std::span<const std::byte> vertices, std::span<const std::uint32_t> indices)
{
    auto place = reserve(static_cast<std::uint32_t>(vertices.size() / vertex_size_), static_cast<std::uint32_t>(indices.size()));
    if (!place) return place;
    const Chunk to = chunks()[place->chunk];
    load.to_buffer(to.vertices, std::uint64_t{place->first_vertex} * vertex_size_, vertices);
    load.to_buffer(to.indices, std::uint64_t{place->first_index} * sizeof(std::uint32_t), std::as_bytes(indices));
    return place;
}

void GeometryStore::remove(const GeometryPlace &place)
{
    std::lock_guard hold(lock_);
    Room &room = rooms_[place.chunk];
    room.vertices.give_back(place.first_vertex, std::max(place.vertex_count, 1u));
    room.indices.give_back(place.first_index, std::max(place.index_count, 1u));
}

std::vector<Chunk> GeometryStore::chunks() const
{
    std::lock_guard hold(lock_);
    std::vector<Chunk> out;
    for (const Room &r : rooms_) out.push_back(r.buffers);
    return out;
}

} // namespace render
