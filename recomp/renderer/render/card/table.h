// A long list of records on the card that grows: shaders index it. A copy stays with the processor.
// add, remove and publish: one thread at a time (render/stock.cpp holds a lock over them). shown and copy: any thread.
#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "render/card/memory.h"
#include "render/card/range_allocator.h"
#include "render/card/uploader.h"

namespace render {

template <class T>
class Table {
public:
    explicit Table(Memory &memory, std::uint32_t room = 4096) : memory_(memory), room_(room) {}

    core::Result<std::uint32_t> add(Uploader &load, std::span<const T> records)
    {
        if (records.empty()) return std::uint32_t{0};
        auto place = places_.take(records.size(), 1);
        if (!buffer_ || !place) {
            const std::uint64_t before = places_.size();
            std::uint64_t size = std::max<std::uint64_t>(room_, before * 2);
            while (size < before + records.size()) size *= 2;
            auto made = memory_.buffer(size * sizeof(T), BufferUse::storage | BufferUse::copied_to | BufferUse::copied_from, MemoryKind::card);
            if (!made) return core::Error{made.error()};
            if (buffer_ && !stale_) load.copy(buffer_, 0, *made, 0, before * sizeof(T));
            buffer_ = *made;
            places_.grow(size);
            copy_.resize(static_cast<std::size_t>(size));
            place = places_.take(records.size(), 1);
            if (!place) return core::Error{"a table on the card did not grow"};
        }
        std::copy(records.begin(), records.end(), copy_.begin() + static_cast<std::ptrdiff_t>(*place));
        if (stale_) load.to_buffer(buffer_, 0, std::as_bytes(std::span<const T>(copy_)));
        else load.to_buffer(buffer_, *place * sizeof(T), std::as_bytes(records));
        stale_ = false;
        return static_cast<std::uint32_t>(*place);
    }

    void write_anew() { stale_ = true; }                                    // the last lot was not copied after all: the next one brings everything

    void remove(std::uint32_t first, std::uint32_t count)                   // no picture being drawn may use them any more
    {
        if (count > 0) places_.give_back(first, count);
    }

    void publish()                      // what was added has reached the card
    {
        auto copy = std::make_shared<const std::vector<T>>(copy_);
        std::lock_guard hold(lock_);
        shown_ = buffer_;
        shown_copy_ = std::move(copy);
    }

    std::shared_ptr<Buffer> shown() const                                   // null while there is nothing in it
    {
        std::lock_guard hold(lock_);
        return shown_;
    }
    std::shared_ptr<const std::vector<T>> copy() const
    {
        std::lock_guard hold(lock_);
        return shown_copy_;
    }

private:
    Memory &memory_;
    std::uint64_t room_;
    std::shared_ptr<Buffer> buffer_;
    RangeAllocator places_{0};
    std::vector<T> copy_;
    bool stale_ = false;                // the buffer has not all that the copy has

    mutable std::mutex lock_;
    std::shared_ptr<Buffer> shown_;
    std::shared_ptr<const std::vector<T>> shown_copy_ = std::make_shared<const std::vector<T>>();
};

} // namespace render
