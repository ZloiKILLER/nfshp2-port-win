// Only in the check build (speed2_check) and in test_platform.
#pragma once
#include <cstddef>

namespace platform {

struct LowMemory {
    std::size_t taken = 0;              // bytes below 4 GB made unusable before main
    std::size_t in_use_before = 0;      // bytes that were already someone's
    bool nothing_left = false;          // no 64 KB below 4 GB can be had any more
};
const LowMemory &low_memory();

} // namespace platform
