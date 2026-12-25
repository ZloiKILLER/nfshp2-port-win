// The program's window.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/native_window.h"
#include "core/result.h"
#include "platform/input.h"

namespace platform {

struct Monitor {
    std::string name;
    int left = 0, top = 0;                              // on the desktop, pixels
    int width = 0, height = 0;
    double refresh = 60;                                // Hz
    float scale = 1;                                    // 1.5: letters are drawn one and a half times as large
    bool primary = false;
};
std::vector<Monitor> list_monitors();

enum class WindowMode : std::uint8_t { windowed, borderless };          // borderless: covers its monitor

struct WindowSetup {
    std::string title;
    int width = 1280;                                   // of the picture, pixels
    int height = 720;
    WindowMode mode = WindowMode::windowed;
    std::string monitor;                                // a name of list_monitors; empty: the primary one
};

struct WindowEvents {                                   // since the last poll
    bool close_asked = false;
    bool resized = false;
    bool focus_changed = false;
    bool monitor_changed = false;                       // moved to another, or its size or rate changed
};

class Window {
public:
    static core::Result<std::unique_ptr<Window>> create(const WindowSetup &setup);
    virtual ~Window() = default;

    virtual WindowEvents poll() = 0;                    // the system's messages: once a picture, from the thread that made the window
    virtual core::NativeWindow native() const = 0;
    virtual std::unique_ptr<Input> make_input() = 0;    // one a window

    virtual int width() const = 0;                      // of the picture, pixels; 0 while minimised
    virtual int height() const = 0;
    virtual bool focused() const = 0;
    virtual Monitor monitor() const = 0;                // the one most of it is on

    virtual void set_mode(WindowMode mode) = 0;
    virtual void set_size(int width, int height) = 0;
    virtual void set_title(const std::string &title) = 0;
    virtual void show_pointer(bool on) = 0;
    virtual void hold_pointer(bool on) = 0;             // stays in the window: MouseState::moved_* go on past its edge
};

} // namespace platform
