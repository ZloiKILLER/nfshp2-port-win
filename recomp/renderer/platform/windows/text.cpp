#include "platform/windows/text.h"

#include "platform/windows/system.h"

namespace platform {

std::wstring wide(std::string_view text)
{
    const int given = static_cast<int>(text.size());
    std::wstring out(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), given, nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), given, out.data(), static_cast<int>(out.size()));
    return out;
}

std::string narrow(std::wstring_view text)
{
    const int given = static_cast<int>(text.size());
    std::string out(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), given, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), given, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

} // namespace platform
