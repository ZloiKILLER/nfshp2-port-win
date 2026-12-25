// The screens: names and rates as the system's settings show them.
#pragma once
#include <string_view>

#include "platform/window.h"
#include "platform/windows/system.h"

namespace platform {

Monitor describe_monitor(HMONITOR monitor);
HMONITOR find_monitor(std::string_view name);           // the primary one if there is none of that name
RECT work_area(HMONITOR monitor);                       // without the taskbar

} // namespace platform
