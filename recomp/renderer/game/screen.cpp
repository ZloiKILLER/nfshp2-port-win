#include "game/screen.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwchar>
#include <vector>

#include "core/log.h"
#include "hw.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dxgi1_6.h>

namespace game {
namespace {

std::atomic<bool> g_in_hdr;

template <class T>
struct Held {                           // a COM object
    T *p = nullptr;
    Held() = default;
    Held(const Held &) = delete;
    Held &operator=(const Held &) = delete;
    ~Held() { drop(); }
    void drop()
    {
        if (p) p->Release();
        p = nullptr;
    }
};

// Windows' "SDR content brightness" of that screen in nits; 0: it does not say.
int white_of(HMONITOR monitor)
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO *>(&info))) return 0;
    UINT32 path_count = 0, mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) return 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) != ERROR_SUCCESS) return 0;
    paths.resize(path_count);
    for (const DISPLAYCONFIG_PATH_INFO &path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof source, path.sourceInfo.adapterId, path.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || std::wcscmp(source.viewGdiDeviceName, info.szDevice) != 0) continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof white, path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS) return 0;
        return static_cast<int>(static_cast<double>(white.SDRWhiteLevel) * 80 / 1000 + 0.5);
    }
    return 0;
}

ScreenLight look()
{
    static Held<IDXGIFactory1> factory;
    if (factory.p && !factory.p->IsCurrent()) factory.drop();           // a screen or its HDR was switched
    if (!factory.p && FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory.p)))) return {};
    const HMONITOR monitor = MonitorFromWindow(static_cast<HWND>(window_handle()), MONITOR_DEFAULTTONEAREST);
    ScreenLight light;
    for (UINT i = 0;; ++i) {
        Held<IDXGIAdapter1> card;
        if (FAILED(factory.p->EnumAdapters1(i, &card.p))) break;
        for (UINT j = 0;; ++j) {
            Held<IDXGIOutput> output;
            if (FAILED(card.p->EnumOutputs(j, &output.p))) break;
            Held<IDXGIOutput6> known;
            DXGI_OUTPUT_DESC1 d{};
            if (FAILED(output.p->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void **>(&known.p))) || FAILED(known.p->GetDesc1(&d)) || d.Monitor != monitor) continue;
            light.hdr = d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            if (const int white = white_of(monitor); white >= 80) light.white = static_cast<float>(std::min(white, 1000));
            light.peak = std::max(d.MaxLuminance >= 100 ? d.MaxLuminance : 1000, light.white);
            return light;
        }
    }
    return light;
}

} // namespace

ScreenLight screen_light()
{
    using Clock = std::chrono::steady_clock;
    static ScreenLight last;
    static Clock::time_point when;
    static bool looked = false;
    if (looked && Clock::now() - when < std::chrono::seconds(1)) return last;
    const ScreenLight now = look();
    if (!looked || now.hdr != last.hdr || now.white != last.white || now.peak != last.peak)
        core::log_info("the screen is {} HDR (peak {:.0f} nits, white {:.0f} nits)", now.hdr ? "in" : "not in", now.peak, now.white);
    last = now, when = Clock::now(), looked = true;
    g_in_hdr = now.hdr;
    return last;
}

bool screen_in_hdr() { return g_in_hdr; }

} // namespace game
