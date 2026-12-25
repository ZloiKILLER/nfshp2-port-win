// The smallest test frame: CHECK(condition) says what failed and goes on; return failures() from main.
#pragma once
#include <cmath>
#include <cstdio>

namespace core::testing {

inline int g_checks = 0;
inline int g_failed = 0;

inline bool check(bool holds, const char *text, const char *file, int line)
{
    ++g_checks;
    if (!holds) {
        ++g_failed;
        std::printf("FAILED %s:%d: %s\n", file, line, text);
    }
    return holds;
}

inline bool near(double a, double b, double by = 1e-5) { return std::abs(a - b) <= by; }

inline int failures(const char *name)
{
    std::printf("%s: %d checks, %d failed\n", name, g_checks, g_failed);
    return g_failed ? 1 : 0;
}

} // namespace core::testing

#define CHECK(condition) ::core::testing::check(static_cast<bool>(condition), #condition, __FILE__, __LINE__)
