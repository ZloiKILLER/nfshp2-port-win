#include "platform/message_box.h"

#include "platform/windows/system.h"
#include "platform/windows/text.h"

namespace platform {

void show_message(std::string_view title, std::string_view text)
{
    MessageBoxW(nullptr, wide(text).c_str(), wide(title).c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

} // namespace platform
