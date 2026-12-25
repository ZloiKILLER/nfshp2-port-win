#include "platform/clock.h"

#include <chrono>

namespace platform {
namespace {
const std::chrono::steady_clock::time_point kStart = std::chrono::steady_clock::now();
}

double now_seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - kStart).count(); }

} // namespace platform
