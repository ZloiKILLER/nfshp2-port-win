#include "platform/paths.h"

#include <vector>

#include "platform/windows/system.h"

namespace platform {

std::filesystem::path program_folder()
{
    std::vector<wchar_t> name(MAX_PATH);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
        if (n == 0) return std::filesystem::current_path();
        if (n < name.size()) return std::filesystem::path(name.data(), name.data() + n).parent_path();
        name.resize(name.size() * 2);
    }
}

} // namespace platform
