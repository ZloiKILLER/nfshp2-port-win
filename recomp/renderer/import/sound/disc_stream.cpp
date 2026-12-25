#include "import/sound/disc_stream.h"

#include <algorithm>

namespace disc {

DiscStream::DiscStream(std::unique_ptr<ByteSource> source, const StreamLayout &layout)
    : source_(std::move(source)), layout_(layout), chunk_(kChunkBytes * static_cast<std::size_t>(layout.channels))
{
}

bool DiscStream::next_chunk()
{
    channel_at_ += chunk_end_;
    chunk_at_ = chunk_end_ = 0;
    std::size_t left = kChunkBytes;
    if (layout_.channel_bytes) left = std::min(left, layout_.channel_bytes - std::min(layout_.channel_bytes, channel_at_));
    if (left < kBlockBytes) return false;
    const std::size_t got = source_->read(chunk_);
    std::fill(chunk_.begin() + static_cast<std::ptrdiff_t>(got), chunk_.end(), std::byte{});
    const bool last = layout_.channel_bytes && channel_at_ + left == layout_.channel_bytes;
    right_at_ = last && layout_.last_right_at ? layout_.last_right_at : kChunkBytes;
    chunk_end_ = std::min(left, got) / kBlockBytes * kBlockBytes;       // a right channel that is cut short ends in silence
    return chunk_end_ > 0;
}

bool DiscStream::next_block()
{
    if (chunk_at_ == chunk_end_ && !next_chunk()) return false;
    const std::span<const std::byte> chunk = chunk_;
    for (std::size_t c = 0; c < static_cast<std::size_t>(layout_.channels); ++c)
        decoders_[c].decode(chunk.subspan(chunk_at_ + (c ? right_at_ : 0)).first<kBlockBytes>(), samples_[c]);
    chunk_at_ += kBlockBytes;
    sample_at_ = 0;
    return true;
}

std::size_t DiscStream::read(std::span<std::int16_t> into)
{
    const auto channels = static_cast<std::size_t>(layout_.channels);
    std::size_t done = 0;
    while (done + channels <= into.size()) {
        if (sample_at_ == kBlockSamples && !next_block()) break;
        const std::size_t count = std::min(kBlockSamples - sample_at_, (into.size() - done) / channels);
        for (std::size_t i = 0; i < count; ++i)
            for (std::size_t c = 0; c < channels; ++c) into[done++] = samples_[c][sample_at_ + i];
        sample_at_ += count;
    }
    return done;
}

bool DiscStream::rewind()
{
    source_->rewind();
    chunk_at_ = chunk_end_ = channel_at_ = 0;
    decoders_[0] = decoders_[1] = {};
    sample_at_ = kBlockSamples;
    return true;
}

double DiscStream::length_seconds() const
{
    return static_cast<double>(layout_.channel_bytes / kBlockBytes * kBlockSamples) / layout_.rate;
}

} // namespace disc
