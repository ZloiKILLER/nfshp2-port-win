// The program's text is UTF-8, the system's is UTF-16.
#pragma once
#include <string>
#include <string_view>

namespace platform {

std::wstring wide(std::string_view text);
std::string narrow(std::wstring_view text);

} // namespace platform
