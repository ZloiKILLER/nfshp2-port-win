#include <chrono>
#include <thread>

#include "platform/clock.h"

namespace platform {

void sleep_until(double seconds)
{
    if (const double left = seconds - now_seconds() - 0.001; left > 0) std::this_thread::sleep_for(std::chrono::duration<double>(left));
    while (now_seconds() < seconds) std::this_thread::yield();
}

} // namespace platform
