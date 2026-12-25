#include "audio/stream_feed.h"

#include <algorithm>
#include <chrono>

namespace audio {
namespace {
constexpr std::size_t kPiece = 2048;                    // frames read at a time, so that all streams get their turn
constexpr auto kPause = std::chrono::milliseconds(10);
}

StreamFeed::StreamFeed(std::unique_ptr<world::SoundStream> source, bool loops)
    : source_(std::move(source)), rate_(std::max(source_->rate(), 1)), channels_(source_->channels() == 2 ? 2 : 1),
      capacity_(std::max(static_cast<std::size_t>(rate_), kPiece * 2)), loops_(loops), ring_(capacity_ * channels_), piece_(kPiece * channels_)
{
}

bool StreamFeed::read_on()
{
    if (given_up_.load(std::memory_order_relaxed)) {
        source_.reset();
        all_read_.store(true, std::memory_order_release);
        return false;
    }
    bool rewound = false;
    while (true) {
        const std::size_t at = written_.load(std::memory_order_relaxed);
        if (at - taken_.load(std::memory_order_acquire) + kPiece > capacity_) return true;
        const std::size_t frames = source_->read(piece_) / channels_;
        for (std::size_t i = 0; i < frames; ++i)
            for (std::size_t c = 0; c < channels_; ++c) ring_[(at + i) % capacity_ * channels_ + c] = piece_[i * channels_ + c];
        written_.store(at + frames, std::memory_order_release);
        if (frames == kPiece) return true;
        const bool again = loops_ && !(rewound && frames == 0) && source_->rewind();        // an empty source must not spin for ever
        rewound = true;
        if (!again) {
            source_.reset();                            // its file is closed here, not in the mix
            all_read_.store(true, std::memory_order_release);
            return false;
        }
    }
}

void StreamFeed::look(std::size_t channel, std::span<float> into) const
{
    std::size_t at = taken_.load(std::memory_order_relaxed) % capacity_;
    for (float &out : into) {
        out = static_cast<float>(ring_[at * channels_ + channel]) * (1.0f / 32768);
        if (++at == capacity_) at = 0;
    }
}

StreamReader::StreamReader() : thread_([this] { run(); }) {}

StreamReader::~StreamReader()
{
    {
        std::lock_guard hold(lock_);
        stop_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

void StreamReader::add(std::shared_ptr<StreamFeed> feed)
{
    {
        std::lock_guard hold(lock_);
        feeds_.push_back(std::move(feed));
    }
    wake_.notify_one();
}

void StreamReader::run()
{
    std::vector<std::shared_ptr<StreamFeed>> now;
    std::unique_lock hold(lock_);
    while (!stop_) {
        now = feeds_;
        hold.unlock();
        bool busy = false;
        std::vector<StreamFeed *> done;
        for (const auto &feed : now) {
            const std::size_t before = feed->ready();
            if (!feed->read_on()) done.push_back(feed.get());
            else busy |= feed->ready() > before;
        }
        now.clear();
        hold.lock();
        std::erase_if(feeds_, [&](const auto &feed) { return std::find(done.begin(), done.end(), feed.get()) != done.end(); });
        if (stop_) break;
        if (feeds_.empty()) wake_.wait(hold, [this] { return stop_ || !feeds_.empty(); });
        else if (!busy) wake_.wait_for(hold, kPause);
    }
}

} // namespace audio
