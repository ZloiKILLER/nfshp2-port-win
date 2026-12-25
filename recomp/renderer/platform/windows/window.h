// The window itself. Window::create shows it; a test may make one that is never shown.
#pragma once
#include <memory>
#include <optional>

#include "platform/window.h"
#include "platform/windows/raw_input.h"
#include "platform/windows/system.h"

namespace platform {

class WindowsWindow final : public Window {
public:
    static core::Result<std::unique_ptr<WindowsWindow>> make(const WindowSetup &setup, bool shown);
    ~WindowsWindow() override;
    WindowsWindow(const WindowsWindow &) = delete;
    WindowsWindow &operator=(const WindowsWindow &) = delete;

    WindowEvents poll() override;
    core::NativeWindow native() const override;
    std::unique_ptr<Input> make_input() override;

    int width() const override { return width_; }
    int height() const override { return height_; }
    bool focused() const override { return focused_; }
    Monitor monitor() const override;

    void set_mode(WindowMode mode) override;
    void set_size(int width, int height) override;
    void set_title(const std::string &title) override;
    void show_pointer(bool on) override;
    void hold_pointer(bool on) override;

    HWND handle() const { return window_; }

private:
    explicit WindowsWindow(bool shown) : shown_(shown) {}
    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l);
    std::optional<LRESULT> handle_message(UINT message, WPARAM w, LPARAM l);
    void read_size();
    void focus(bool on);
    void look_at_monitor();
    void cover_monitor();
    void apply_hold();

    const bool shown_;                                  // false: a test's window, never on the screen
    HWND window_ = nullptr;
    std::weak_ptr<RawInput> input_;                     // the Input object keeps it alive
    WindowEvents events_;
    int width_ = 0, height_ = 0;
    bool focused_ = false;
    WindowMode mode_ = WindowMode::windowed;
    WINDOWPLACEMENT windowed_place_{};                  // to come back to from borderless
    HMONITOR monitor_ = nullptr;
    bool pointer_shown_ = true, pointer_held_ = false, clipped_ = false;
    bool painted_ = false;                              // black, once, before the first picture
};

} // namespace platform
