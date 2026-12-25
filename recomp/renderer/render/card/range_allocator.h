// Places in a row of units (bytes of a memory block, vertices of a buffer): given out, given back, neighbours joined again.
#pragma once
#include <cstdint>
#include <map>
#include <optional>

namespace render {

class RangeAllocator {
public:
    explicit RangeAllocator(std::uint64_t size = 0) : size_(size) { if (size) free_[0] = size; }

    std::optional<std::uint64_t> take(std::uint64_t count, std::uint64_t alignment = 1);       // the first place that is big enough
    void give_back(std::uint64_t first, std::uint64_t count);
    void grow(std::uint64_t size);

    std::uint64_t size() const { return size_; }
    std::uint64_t used() const { return used_; }

private:
    std::uint64_t size_ = 0;
    std::uint64_t used_ = 0;
    std::map<std::uint64_t, std::uint64_t> free_;       // first -> count
};

} // namespace render
