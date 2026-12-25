#include "platform/windows/fine_wait.h"

#include <cstdint>

#include "platform/windows/system.h"

namespace platform {
namespace {

class FineTimer {
public:
    FineTimer() : timer_(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)) {}
    ~FineTimer()
    {
        if (timer_) CloseHandle(timer_);
    }
    FineTimer(const FineTimer &) = delete;
    FineTimer &operator=(const FineTimer &) = delete;

    void wait(double seconds)
    {
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<std::int64_t>(seconds * 1e7);       // from now, in tenths of a microsecond
        if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer_, INFINITE);
        else Sleep(static_cast<DWORD>(seconds * 1000));
    }

private:
    HANDLE timer_;                                      // null before Windows 10 1803
};

} // namespace

void fine_wait(double seconds)
{
    thread_local FineTimer timer;
    if (seconds > 0) timer.wait(seconds);
}

} // namespace platform
