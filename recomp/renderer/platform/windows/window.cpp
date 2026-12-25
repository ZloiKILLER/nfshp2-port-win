#include "platform/windows/window.h"

#include <algorithm>
#include <format>
#include <utility>

#include "core/log.h"
#include "platform/windows/monitors.h"
#include "platform/windows/text.h"

namespace platform {
namespace {

constexpr const wchar_t *kClass = L"speed2_window";
constexpr DWORD kWindowed = WS_OVERLAPPEDWINDOW, kBorderless = WS_POPUP;
constexpr int kSmallestWidth = 320, kSmallestHeight = 180;

SIZE with_frame(int width, int height, UINT dpi)
{
    RECT r{0, 0, width, height};
    AdjustWindowRectExForDpi(&r, kWindowed, FALSE, 0, dpi);
    return {r.right - r.left, r.bottom - r.top};
}

UINT dpi_of(HMONITOR monitor) { return static_cast<UINT>(describe_monitor(monitor).scale * 96.0f + 0.5f); }

// In the middle of the screen, no larger than fits there with its frame.
RECT windowed_place(HMONITOR monitor, int width, int height)
{
    const RECT area = work_area(monitor);
    SIZE size = with_frame(std::max(width, kSmallestWidth), std::max(height, kSmallestHeight), dpi_of(monitor));
    size.cx = std::min(size.cx, area.right - area.left);
    size.cy = std::min(size.cy, area.bottom - area.top);
    const LONG left = area.left + (area.right - area.left - size.cx) / 2, top = area.top + (area.bottom - area.top - size.cy) / 2;
    return {left, top, left + size.cx, top + size.cy};
}

class WindowInput final : public Input {
public:
    explicit WindowInput(std::shared_ptr<RawInput> raw) : raw_(std::move(raw)) {}
    const InputState &poll() override { return raw_->poll(); }
    void rumble(int pad, const Rumble &strength) override { raw_->rumble(pad, strength); }
    void wheel_force(int, float) override {}            // no steering wheels yet: InputState::wheels is always empty

private:
    std::shared_ptr<RawInput> raw_;
};

} // namespace

core::Result<std::unique_ptr<Window>> Window::create(const WindowSetup &setup)
{
    auto made = WindowsWindow::make(setup, true);
    if (!made) return core::Error{made.error()};
    return std::unique_ptr<Window>(std::move(*made));
}

core::Result<std::unique_ptr<WindowsWindow>> WindowsWindow::make(const WindowSetup &setup, bool shown)
{
    // All sizes here are true pixels. The program's manifest says so too; this is for programs without one, and fails harmlessly after it.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HINSTANCE program = GetModuleHandleW(nullptr);
    WNDCLASSEXW kind{};
    kind.cbSize = sizeof kind;
    kind.style = CS_HREDRAW | CS_VREDRAW;
    kind.lpfnWndProc = procedure;
    kind.hInstance = program;
    kind.hIcon = LoadIconW(program, MAKEINTRESOURCEW(1));
    kind.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));       // the arrow
    kind.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    kind.lpszClassName = kClass;
    if (!RegisterClassExW(&kind) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return core::Error{std::format("the window's class cannot be registered (error {})", GetLastError())};

    std::unique_ptr<WindowsWindow> made(new WindowsWindow(shown));
    const HMONITOR monitor = find_monitor(setup.monitor);
    const RECT place = windowed_place(monitor, setup.width, setup.height);
    made->monitor_ = monitor;
    if (!CreateWindowExW(0, kClass, wide(setup.title).c_str(), kWindowed, place.left, place.top, place.right - place.left, place.bottom - place.top, nullptr,
                         nullptr, program, made.get()))
        return core::Error{std::format("the window cannot be made (error {})", GetLastError())};
    made->read_size();
    if (setup.mode == WindowMode::borderless) made->set_mode(WindowMode::borderless);
    if (shown) {
        ShowWindow(made->window_, SW_SHOW);
        SetForegroundWindow(made->window_);
        // A gamepad moves no mouse: without this the screen goes dark in the middle of a drive.
        SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
    }
    made->events_ = {};
    return made;
}

WindowsWindow::~WindowsWindow()
{
    if (shown_) SetThreadExecutionState(ES_CONTINUOUS);
    if (clipped_) ClipCursor(nullptr);
    if (window_) DestroyWindow(window_);
}

WindowEvents WindowsWindow::poll()
{
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            events_.close_asked = true;
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return std::exchange(events_, {});
}

core::NativeWindow WindowsWindow::native() const { return {core::WindowSystem::windows, GetModuleHandleW(nullptr), window_}; }

std::unique_ptr<Input> WindowsWindow::make_input()
{
    auto raw = std::make_shared<RawInput>(window_);
    input_ = raw;
    return std::make_unique<WindowInput>(std::move(raw));
}

Monitor WindowsWindow::monitor() const { return describe_monitor(monitor_); }

LRESULT CALLBACK WindowsWindow::procedure(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE) {
        auto *self = static_cast<WindowsWindow *>(reinterpret_cast<const CREATESTRUCTW *>(l)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto *self = reinterpret_cast<WindowsWindow *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self) {
        if (message == WM_NCDESTROY) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            self->window_ = nullptr;
        } else if (const auto answer = self->handle_message(message, w, l)) {
            return *answer;
        }
    }
    return DefWindowProcW(window, message, w, l);
}

// None: the system does what it does with that message.
std::optional<LRESULT> WindowsWindow::handle_message(UINT message, WPARAM w, LPARAM l)
{
    const std::shared_ptr<RawInput> input = input_.lock();
    switch (message) {
    case WM_CLOSE: events_.close_asked = true; return 0;
    case WM_SIZE: read_size(); return std::nullopt;
    case WM_WINDOWPOSCHANGED: look_at_monitor(); return std::nullopt;   // WM_SIZE and WM_MOVE come out of it
    case WM_MOVE: apply_hold(); return std::nullopt;
    case WM_EXITSIZEMOVE: apply_hold(); return std::nullopt;
    case WM_GETMINMAXINFO: {
        MINMAXINFO &limits = *reinterpret_cast<MINMAXINFO *>(l);
        const SIZE least = with_frame(kSmallestWidth, kSmallestHeight, window_ ? GetDpiForWindow(window_) : 96);
        limits.ptMinTrackSize = {least.cx, least.cy};
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT &place = *reinterpret_cast<const RECT *>(l);
        if (mode_ == WindowMode::windowed)
            SetWindowPos(window_, nullptr, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_NOZORDER | SWP_NOACTIVATE);
        events_.monitor_changed = true;
        return 0;
    }
    case WM_DISPLAYCHANGE:
        monitor_ = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
        events_.monitor_changed = true;
        if (mode_ == WindowMode::borderless) cover_monitor();
        return 0;

    case WM_SETFOCUS: focus(true); return std::nullopt;
    case WM_KILLFOCUS: focus(false); return std::nullopt;
    case WM_ERASEBKGND:
        if (painted_) return 1;                         // the renderer's pictures cover it all
        painted_ = true;
        return std::nullopt;
    case WM_SETCURSOR:
        if (LOWORD(l) != HTCLIENT || pointer_shown_) return std::nullopt;
        SetCursor(nullptr);
        return TRUE;

    case WM_INPUT:
        if (input) input->message(reinterpret_cast<HRAWINPUT>(l));
        return std::nullopt;                            // the system frees it
    case WM_INPUT_DEVICE_CHANGE:
        if (input) input->device_changed(w, reinterpret_cast<HANDLE>(l));
        return 0;
    case WM_DEVICECHANGE:
        if (input) input->something_plugged_in();
        return std::nullopt;
    case WM_CHAR:
        if (input) input->letter(static_cast<wchar_t>(w));
        return 0;

    // Alt and F10 alone would open the window's menu and stop the game; Alt with a key it does not know would beep.
    case WM_SYSCHAR: return 0;
    case WM_MENUCHAR: return MAKELRESULT(0, MNC_CLOSE);
    case WM_SYSKEYDOWN:
        if (w == VK_F10) return 0;
        return std::nullopt;                            // Alt+F4 becomes WM_CLOSE
    case WM_SYSCOMMAND: {
        const WPARAM command = w & 0xfff0;
        if (command == SC_KEYMENU || (focused_ && (command == SC_SCREENSAVE || command == SC_MONITORPOWER))) return 0;
        return std::nullopt;
    }
    default: return std::nullopt;
    }
}

void WindowsWindow::read_size()
{
    RECT client{};
    if (!window_ || !GetClientRect(window_, &client)) return;
    const bool minimised = IsIconic(window_) != FALSE;
    const int width = minimised ? 0 : client.right, height = minimised ? 0 : client.bottom;
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    events_.resized = true;
    apply_hold();
}

void WindowsWindow::focus(bool on)
{
    if (focused_ == on) return;
    focused_ = on;
    events_.focus_changed = true;
    if (const auto input = input_.lock()) input->focus(on);
    apply_hold();
}

void WindowsWindow::look_at_monitor()
{
    const HMONITOR now = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
    if (now == monitor_ || IsIconic(window_)) return;
    monitor_ = now;
    events_.monitor_changed = true;
}

void WindowsWindow::cover_monitor()
{
    MONITORINFO info{};
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(monitor_, &info)) return;
    const RECT &r = info.rcMonitor;
    SetWindowPos(window_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

void WindowsWindow::set_mode(WindowMode mode)
{
    if (mode == mode_) return;
    const LONG_PTR visible = GetWindowLongPtrW(window_, GWL_STYLE) & WS_VISIBLE;
    if (mode == WindowMode::borderless) {
        windowed_place_.length = sizeof windowed_place_;
        GetWindowPlacement(window_, &windowed_place_);
        mode_ = mode;                                   // before the calls below: they send messages that ask for it
        SetWindowLongPtrW(window_, GWL_STYLE, static_cast<LONG_PTR>(kBorderless) | visible);
        cover_monitor();
    } else {
        mode_ = mode;
        SetWindowLongPtrW(window_, GWL_STYLE, static_cast<LONG_PTR>(kWindowed) | visible);
        if (!shown_) windowed_place_.showCmd = SW_HIDE;
        else if (windowed_place_.showCmd != SW_SHOWMAXIMIZED) windowed_place_.showCmd = SW_SHOWNORMAL;
        SetWindowPlacement(window_, &windowed_place_);
        SetWindowPos(window_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    read_size();
    look_at_monitor();
}

void WindowsWindow::set_size(int width, int height)
{
    const RECT place = windowed_place(monitor_, width, height);
    if (mode_ == WindowMode::borderless) {              // for when the window comes back
        const RECT area = work_area(monitor_);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        GetMonitorInfoW(monitor_, &info);
        // a placement counts from the work area, not from the screen's corner
        const LONG dx = info.rcMonitor.left - area.left, dy = info.rcMonitor.top - area.top;
        windowed_place_.rcNormalPosition = {place.left + dx, place.top + dy, place.right + dx, place.bottom + dy};
        windowed_place_.showCmd = SW_SHOWNORMAL;
        return;
    }
    if (shown_ && (IsZoomed(window_) || IsIconic(window_))) ShowWindow(window_, SW_RESTORE);
    SetWindowPos(window_, nullptr, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_NOZORDER | SWP_NOACTIVATE);
    read_size();
}

void WindowsWindow::set_title(const std::string &title) { SetWindowTextW(window_, wide(title).c_str()); }

void WindowsWindow::show_pointer(bool on)
{
    if (pointer_shown_ == on) return;
    pointer_shown_ = on;
    POINT at{};
    RECT client{};
    if (!focused_ || !GetCursorPos(&at) || !ScreenToClient(window_, &at) || !GetClientRect(window_, &client) || !PtInRect(&client, at)) return;
    SetCursor(on ? LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)) : nullptr);            // now, not at the next move of the mouse
}

void WindowsWindow::hold_pointer(bool on)
{
    pointer_held_ = on;
    apply_hold();
}

// The pointer belongs to all programs: it is held only while this window is the one in front.
void WindowsWindow::apply_hold()
{
    const bool hold = pointer_held_ && focused_ && width_ > 0;
    if (!hold) {
        if (clipped_) ClipCursor(nullptr);
        clipped_ = false;
        return;
    }
    RECT client{};
    GetClientRect(window_, &client);
    POINT corner{0, 0};
    ClientToScreen(window_, &corner);
    OffsetRect(&client, corner.x, corner.y);
    clipped_ = ClipCursor(&client) != FALSE;
}

} // namespace platform
