#include "core/jobs.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace core {

struct JobPool::State {
    std::mutex lock;
    std::condition_variable wake;           // a job came, or the end
    std::condition_variable idle;           // the last job is done
    std::deque<std::function<void()>> jobs;
    std::size_t busy = 0;
    bool end = false;
    std::vector<std::thread> threads;

    void run()
    {
        std::unique_lock hold(lock);
        for (;;) {
            wake.wait(hold, [this] { return end || !jobs.empty(); });
            if (jobs.empty()) return;
            std::function<void()> job = std::move(jobs.front());
            jobs.pop_front();
            ++busy;
            hold.unlock();
            job();
            job = nullptr;
            hold.lock();
            if (--busy == 0 && jobs.empty()) idle.notify_all();
        }
    }
};

JobPool::JobPool(unsigned workers) : state_(std::make_unique<State>())
{
    if (workers == 0) workers = std::max(2u, std::thread::hardware_concurrency()) - 1;
    for (unsigned i = 0; i < workers; ++i) state_->threads.emplace_back([s = state_.get()] { s->run(); });
}

JobPool::~JobPool()
{
    {
        std::lock_guard hold(state_->lock);
        state_->end = true;
    }
    state_->wake.notify_all();
    for (std::thread &t : state_->threads) t.join();
}

unsigned JobPool::workers() const { return static_cast<unsigned>(state_->threads.size()); }

void JobPool::post(std::function<void()> job)
{
    {
        std::lock_guard hold(state_->lock);
        state_->jobs.push_back(std::move(job));
    }
    state_->wake.notify_one();
}

void JobPool::wait_idle()
{
    std::unique_lock hold(state_->lock);
    state_->idle.wait(hold, [this] { return state_->jobs.empty() && state_->busy == 0; });
}

void JobPool::parallel_for(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)> &work)
{
    if (count == 0) return;
    grain = std::max<std::size_t>(grain, 1);
    const std::size_t pieces = (count + grain - 1) / grain;

    // Shared with the helpers: a helper that starts after the last piece was taken finds nothing to do and never touches `work`.
    struct Loop {
        std::atomic<std::size_t> next = 0;
        std::atomic<std::size_t> done = 0;
        std::mutex lock;
        std::condition_variable finished;
    };
    auto loop = std::make_shared<Loop>();
    auto pull = [loop, pieces, count, grain, &work] {
        for (;;) {
            const std::size_t piece = loop->next.fetch_add(1);
            if (piece >= pieces) return;
            work(piece * grain, std::min(count, (piece + 1) * grain));
            if (loop->done.fetch_add(1) + 1 == pieces) {
                std::lock_guard hold(loop->lock);
                loop->finished.notify_all();
            }
        }
    };
    const std::size_t helpers = std::min<std::size_t>(workers(), pieces - 1);
    for (std::size_t i = 0; i < helpers; ++i) post(pull);
    pull();
    std::unique_lock hold(loop->lock);
    loop->finished.wait(hold, [&] { return loop->done == pieces; });
}

} // namespace core
