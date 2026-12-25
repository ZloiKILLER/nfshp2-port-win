#include "render/card/frame.h"

#include <algorithm>

#include "core/log.h"

namespace render {
namespace {
constexpr std::uint64_t kPiece = std::uint64_t{4} << 20;
constexpr std::uint64_t kAlign = 256;
}

std::uint32_t pixel_bytes(Format format)
{
    switch (format) {
    case Format::none: return 0;
    case Format::r8: return 1;
    case Format::rg8: return 2;
    case Format::rgba8:
    case Format::bgra8:
    case Format::rgba10:
    case Format::bgra10:
    case Format::rg16f:
    case Format::r32f:
    case Format::rgb11f:
    case Format::depth: return 4;
    case Format::rgba16f: return 8;
    }
    return 0;
}

std::shared_ptr<Buffer> BufferPool::take(std::uint64_t size)
{
    const auto self = shared_from_this();
    std::shared_ptr<Buffer> found;
    {
        std::lock_guard hold(lock_);
        const auto it = std::find_if(free_.begin(), free_.end(), [&](const auto &b) { return b->size() >= size; });
        if (it != free_.end()) {
            found = std::move(*it);
            free_.erase(it);
        }
    }
    if (!found) {
        auto made = memory_.buffer(std::max(size, kPiece), BufferUse::storage | BufferUse::uniform | BufferUse::vertices | BufferUse::indices | BufferUse::draw_commands | BufferUse::copied_from,
                                   MemoryKind::written);
        if (!made) {
            core::log_error("{}", made.error());
            return nullptr;
        }
        found = *made;
    }
    found->write_anew();
    Buffer *const raw = found.get();
    return {raw, [self, found](Buffer *) {
                std::lock_guard hold(self->lock_);
                self->free_.push_back(found);
            }};
}

Slice WrittenMemory::take(std::size_t size)
{
    const std::uint64_t room = std::max<std::uint64_t>((size + kAlign - 1) / kAlign * kAlign, kAlign);
    if (buffers_.empty() || filled_ + room > buffers_.back()->size()) {
        auto more = pool_->take(room);
        if (!more) return {};
        buffers_.push_back(std::move(more));
        filled_ = 0;
    }
    Slice s;
    s.buffer = buffers_.back();
    s.at = filled_;
    s.bytes = s.buffer->mapped().subspan(static_cast<std::size_t>(filled_), std::max<std::size_t>(size, 16));
    filled_ += room;
    return s;
}

void DrawnFrame::add_time(const char *name, double ms)
{
    const auto same = std::find_if(times_.begin(), times_.end(), [&](const PassTime &t) { return t.name == name; });
    if (same != times_.end()) same->ms += ms;
    else times_.push_back({name, ms});
}

} // namespace render
