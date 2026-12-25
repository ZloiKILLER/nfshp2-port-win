// Worker threads. One pool is made by the program and handed to who needs it.
#pragma once
#include <cstddef>
#include <functional>
#include <memory>

namespace core {

class JobPool {
public:
    explicit JobPool(unsigned workers = 0);             // 0: one less than the processor's threads, at least one
    ~JobPool();
    JobPool(const JobPool &) = delete;
    JobPool &operator=(const JobPool &) = delete;

    unsigned workers() const;

    // work(first, last) over [0, count) in pieces of at most `grain`; the caller works too and returns when all is done.
    // May be called from inside a job: the inner call then helps with its own pieces.
    void parallel_for(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)> &work);

    // Runs later on a worker; wait_idle returns when all posted jobs are done.
    void post(std::function<void()> job);
    void wait_idle();

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace core
