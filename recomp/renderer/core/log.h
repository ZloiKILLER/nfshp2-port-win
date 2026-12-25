// One log for the whole program: to the file opened with open_log and, if asked, to the console. Any thread may write.
#pragma once
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

namespace core {

enum class LogLevel { info, warning, error };

bool open_log(const std::filesystem::path &file);
void echo_log_to_console(bool on);
void write_log(LogLevel level, std::string_view text);
int logged_errors();                                    // how many errors since the start

template <class... Args>
void log_info(std::format_string<Args...> f, Args &&...args)
{
    write_log(LogLevel::info, std::format(f, std::forward<Args>(args)...));
}
template <class... Args>
void log_warning(std::format_string<Args...> f, Args &&...args)
{
    write_log(LogLevel::warning, std::format(f, std::forward<Args>(args)...));
}
template <class... Args>
void log_error(std::format_string<Args...> f, Args &&...args)
{
    write_log(LogLevel::error, std::format(f, std::forward<Args>(args)...));
}

} // namespace core
