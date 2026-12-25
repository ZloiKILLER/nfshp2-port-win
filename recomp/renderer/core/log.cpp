#include "core/log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace core {
namespace {

struct LogState {
    std::mutex lock;
    std::FILE *file = nullptr;
    bool console = false;
    std::atomic<int> errors = 0;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

LogState &state()
{
    static LogState s;
    return s;
}

} // namespace

bool open_log(const std::filesystem::path &file)
{
    LogState &s = state();
    std::lock_guard hold(s.lock);
    if (s.file) std::fclose(s.file);
#ifdef _WIN32
    s.file = nullptr;
    _wfopen_s(&s.file, file.c_str(), L"wb");
#else
    s.file = std::fopen(file.c_str(), "wb");
#endif
    return s.file != nullptr;
}

void echo_log_to_console(bool on)
{
    LogState &s = state();
    std::lock_guard hold(s.lock);
    s.console = on;
}

void write_log(LogLevel level, std::string_view text)
{
    LogState &s = state();
    if (level == LogLevel::error) ++s.errors;
    const char *mark = level == LogLevel::error ? "error: " : level == LogLevel::warning ? "warning: " : "";
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
    std::lock_guard hold(s.lock);
    if (s.file) {
        std::fprintf(s.file, "%9.3f  %s%.*s\n", seconds, mark, static_cast<int>(text.size()), text.data());
        std::fflush(s.file);
    }
    if (s.console) std::fprintf(level == LogLevel::info ? stdout : stderr, "%s%.*s\n", mark, static_cast<int>(text.size()), text.data());
}

int logged_errors() { return state().errors; }

} // namespace core
