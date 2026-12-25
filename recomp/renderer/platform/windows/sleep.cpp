#include <thread>

#include "platform/clock.h"
#include "platform/windows/fine_wait.h"

namespace platform {

void sleep_until(double seconds)
{
    fine_wait(seconds - now_seconds() - 0.001);         // the timer takes all but the last millisecond, the rest is waited out
    while (now_seconds() < seconds) std::this_thread::yield();
}

} // namespace platform
