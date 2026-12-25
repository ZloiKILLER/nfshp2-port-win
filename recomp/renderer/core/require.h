// A condition that must hold in every build: otherwise the reason goes to the log and the program ends there.
#pragma once
#include <source_location>
#include <string_view>

namespace core {

[[noreturn]] void fail(std::string_view reason, std::source_location where = std::source_location::current());

inline void require(bool holds, std::string_view reason, std::source_location where = std::source_location::current())
{
    if (!holds) [[unlikely]]
        fail(reason, where);
}

} // namespace core
