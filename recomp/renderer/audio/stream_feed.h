// Streams read ahead: a worker thread reads each source into a ring of one second, the mix takes from it and never waits.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

#include "world/streams.h"

namespace audio {

class StreamFeed {
public:
    StreamFeed(std::unique_ptr<world::SoundStream> source, bool loops);

    int rate() const { return rate_; }
    std::size_t channels() const { return channels_; }

    // The worker's side. False: there is nothing more to read, ever.
    bool read_on();

    // The mix's side.
    std::size_t ready() const { return written_.load(std::memory_order_acquire) - taken_.load(std::memory_order_relaxed); }     // frames
    bool all_read() const { return all_read_.load(std::memory_order_acquire); }
    bool can_begin() const { return all_read() || ready() >= capacity_ / 16; }
    void look(std::size_t channel, std::span<float> into) const;        // the next frames; there must be that many
    void take(std::size_t frames) { taken_.store(taken_.load(std::memory_order_relaxed) + frames, std::memory_order_release); }
    void give_up() { given_up_.store(true, std::memory_order_relaxed); }                                    // nobody listens any more

private:
    std::unique_ptr<world::SoundStream> source_;        // the worker's alone; gone when all is read
    int rate_;
    std::size_t channels_, capacity_;                   // frames
    bool loops_;
    std::vector<std::int16_t> ring_, piece_;
    std::atomic<std::size_t> written_ = 0, taken_ = 0;
    std::atomic<bool> all_read_ = false, given_up_ = false;
};

class StreamReader {
public:
    StreamReader();
    ~StreamReader();
    void add(std::shared_ptr<StreamFeed> feed);

private:
    void run();

    std::mutex lock_;
    std::condition_variable wake_;
    std::vector<std::shared_ptr<StreamFeed>> feeds_;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace audio
