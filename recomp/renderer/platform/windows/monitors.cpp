#include "platform/windows/monitors.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cwchar>
#include <format>
#include <string>
#include <vector>

#include "platform/windows/text.h"

#pragma comment(lib, "shcore")

namespace platform {
namespace {

struct Named {                                          // what only the display configuration knows
    std::string name;
    double refresh = 0;
};

// By the device's name (\\.\DISPLAY1): the screen's own name, and its rate as a fraction (59.94, not 59).
Named look_up(const wchar_t *device)
{
    UINT32 path_count = 0, mode_count = 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG result = ERROR_INSUFFICIENT_BUFFER;
    for (int attempt = 0; attempt < 3 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt) {       // it may change between the two calls
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) return {};
        paths.resize(path_count);
        modes.resize(mode_count);
        result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr);
    }
    if (result != ERROR_SUCCESS) return {};
    paths.resize(path_count);
    for (const DISPLAYCONFIG_PATH_INFO &path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof source, path.sourceInfo.adapterId, path.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || std::wcscmp(source.viewGdiDeviceName, device) != 0) continue;
        Named found;
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof target, path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS) found.name = narrow(target.monitorFriendlyDeviceName);
        const DISPLAYCONFIG_RATIONAL rate = path.targetInfo.refreshRate;
        if (rate.Denominator != 0) found.refresh = static_cast<double>(rate.Numerator) / rate.Denominator;
        return found;
    }
    return {};
}

std::vector<HMONITOR> all_monitors()
{
    std::vector<HMONITOR> found;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM list) -> BOOL {
            reinterpret_cast<std::vector<HMONITOR> *>(list)->push_back(monitor);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

Monitor describe(HMONITOR monitor)
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(monitor, &info)) return {};
    Monitor m;
    m.left = info.rcMonitor.left;
    m.top = info.rcMonitor.top;
    m.width = info.rcMonitor.right - info.rcMonitor.left;
    m.height = info.rcMonitor.bottom - info.rcMonitor.top;
    m.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    UINT dpi_x = 96, dpi_y = 96;
    if (GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y) == S_OK) m.scale = static_cast<float>(dpi_x) / 96.0f;
    const Named named = look_up(info.szDevice);
    m.name = named.name.empty() ? narrow(info.szDevice) : named.name;
    m.refresh = named.refresh;
    if (m.refresh < 1) {
        DEVMODEW mode{};
        mode.dmSize = sizeof mode;
        const bool known = EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1;
        m.refresh = known ? static_cast<double>(mode.dmDisplayFrequency) : 60.0;
    }
    return m;
}

struct Found {
    HMONITOR handle;
    Monitor monitor;
};

// Two screens of one make have one name: the second gets a number, so that the settings file can tell them apart.
std::vector<Found> named_monitors()
{
    std::vector<Found> found;
    for (HMONITOR handle : all_monitors()) found.push_back({handle, describe(handle)});
    std::stable_sort(found.begin(), found.end(), [](const Found &a, const Found &b) {
        return a.monitor.left != b.monitor.left ? a.monitor.left < b.monitor.left : a.monitor.top < b.monitor.top;
    });
    std::vector<std::string> plain;
    for (Found &f : found) {
        const auto same = std::count(plain.begin(), plain.end(), f.monitor.name);
        plain.push_back(f.monitor.name);
        if (same > 0) f.monitor.name += std::format(" ({})", same + 1);
    }
    return found;
}

} // namespace

Monitor describe_monitor(HMONITOR monitor)
{
    for (const Found &f : named_monitors())
        if (f.handle == monitor) return f.monitor;
    return describe(monitor);
}

HMONITOR find_monitor(std::string_view name)
{
    if (!name.empty())
        for (const Found &f : named_monitors())
            if (f.monitor.name == name) return f.handle;
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

RECT work_area(HMONITOR monitor)
{
    MONITORINFO info{};
    info.cbSize = sizeof info;
    return GetMonitorInfoW(monitor, &info) ? info.rcWork : RECT{0, 0, 1280, 720};
}

std::vector<Monitor> list_monitors()
{
    std::vector<Monitor> list;
    for (Found &f : named_monitors()) list.push_back(std::move(f.monitor));
    return list;
}

} // namespace platform
