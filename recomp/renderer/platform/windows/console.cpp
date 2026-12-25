#include "platform/console.h"

#include <windows.h>

namespace platform {

void close_own_console()
{
    DWORD users[2];
    if (GetConsoleProcessList(users, 2) == 1) FreeConsole();
}

} // namespace platform
