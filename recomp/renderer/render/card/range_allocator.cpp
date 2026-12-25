#include "render/card/range_allocator.h"

#include "core/require.h"

namespace render {

std::optional<std::uint64_t> RangeAllocator::take(std::uint64_t count, std::uint64_t alignment)
{
    if (count == 0) return 0;
    for (auto it = free_.begin(); it != free_.end(); ++it) {
        const auto [first, room] = *it;
        const std::uint64_t at = (first + alignment - 1) / alignment * alignment, end = first + room;
        if (at + count > end) continue;
        free_.erase(it);
        if (at > first) free_[first] = at - first;
        if (at + count < end) free_[at + count] = end - (at + count);
        used_ += count;
        return at;
    }
    return std::nullopt;
}

void RangeAllocator::give_back(std::uint64_t first, std::uint64_t count)
{
    if (count == 0) return;
    core::require(count <= used_, "a place is given back twice");
    used_ -= count;
    auto after = free_.lower_bound(first);
    if (after != free_.end() && after->first == first + count) {
        count += after->second;
        after = free_.erase(after);
    }
    if (after != free_.begin()) {
        const auto before = std::prev(after);
        if (before->first + before->second == first) {
            before->second += count;
            return;
        }
    }
    free_[first] = count;
}

void RangeAllocator::grow(std::uint64_t size)
{
    if (size <= size_) return;
    const std::uint64_t more = size - size_, from = size_;
    size_ = size;
    used_ += more;
    give_back(from, more);
}

} // namespace render
