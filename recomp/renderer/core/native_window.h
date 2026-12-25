// The system's window as the renderer needs it to make a surface, with no system header.
#pragma once

namespace core {

enum class WindowSystem { none, windows, android };

struct NativeWindow {
    WindowSystem system = WindowSystem::none;
    void *instance = nullptr;           // windows: the program's module; android: unused
    void *window = nullptr;             // windows: the window; android: the ANativeWindow
};

} // namespace core
