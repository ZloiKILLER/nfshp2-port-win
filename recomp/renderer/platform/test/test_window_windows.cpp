// The window's code without a window on the screen: it is made, never shown and never in front.
#include <memory>

#include "core/testing.h"
#include "platform/test/parts.h"
#include "platform/windows/window.h"

using platform::Key;
using platform::MouseButton;
using platform::WindowMode;
using platform::WindowsWindow;

namespace {

void test_sizes(WindowsWindow &window)
{
    CHECK(window.width() == 640 && window.height() == 360 && !window.focused());
    CHECK(!IsWindowVisible(window.handle()));
    CHECK(window.native().system == core::WindowSystem::windows && window.native().window == window.handle());
    window.poll();
    window.set_size(800, 450);
    CHECK(window.width() == 800 && window.height() == 450 && window.poll().resized && !window.poll().resized);

    const platform::Monitor monitor = window.monitor();
    CHECK(monitor.primary && monitor.width > 0 && monitor.refresh > 20);
    window.set_mode(WindowMode::borderless);
    CHECK(window.width() == monitor.width && window.height() == monitor.height);
    RECT place{};
    GetWindowRect(window.handle(), &place);
    CHECK(place.left == monitor.left && place.top == monitor.top);
    window.set_size(960, 540);                          // while it covers the screen: for later
    CHECK(window.width() == monitor.width);
    window.set_mode(WindowMode::windowed);
    CHECK(window.width() == 960 && window.height() == 540);
    window.set_mode(WindowMode::borderless);
    window.set_mode(WindowMode::windowed);
    CHECK(window.width() == 960 && window.height() == 540);
    window.set_size(100000, 100000);                    // no larger than the screen has room for
    CHECK(window.width() <= monitor.width && window.height() < monitor.height);
    CHECK(!IsWindowVisible(window.handle()));

    window.poll();
    SendMessageW(window.handle(), WM_CLOSE, 0, 0);
    CHECK(window.poll().close_asked && IsWindow(window.handle()));
}

RAWKEYBOARD key(USHORT code, USHORT flags, USHORT vkey = 0) { return {.MakeCode = code, .Flags = flags, .VKey = vkey}; }

void test_input()
{
    platform::RawInput input(nullptr);                  // hears nobody
    input.focus(true);
    input.key(key(0x11, 0));
    input.key(key(0x11, 0));                            // repeats itself
    input.key(key(0x2a, RI_KEY_E0, 0xff));              // the false shift before an arrow
    input.key(key(0x48, RI_KEY_E0));
    input.key(key(0x48, RI_KEY_E0 | RI_KEY_BREAK));
    input.key(key(0x1d, RI_KEY_E1));                    // Pause
    const platform::InputState first = input.poll();
    CHECK(first.keyboard.is_down(Key::w) && first.keyboard.was_pressed(Key::w));
    CHECK(!first.keyboard.is_down(Key::up) && first.keyboard.was_pressed(Key::up));     // a tap shorter than a picture is not lost
    CHECK(first.keyboard.was_pressed(Key::pause) && first.keyboard.pressed.count() == 3);
    const platform::InputState second = input.poll();
    CHECK(second.keyboard.is_down(Key::w) && second.keyboard.pressed.none());

    RAWMOUSE mouse{};
    mouse.lLastX = 7;
    mouse.lLastY = -3;
    mouse.usButtonFlags = RI_MOUSE_WHEEL | RI_MOUSE_MIDDLE_BUTTON_DOWN;
    mouse.usButtonData = static_cast<USHORT>(-WHEEL_DELTA);
    input.mouse(mouse);
    input.mouse(mouse);
    const platform::InputState third = input.poll();
    CHECK(third.mouse.moved_x == 14 && third.mouse.moved_y == -6 && third.mouse.wheel == -2);
    CHECK(third.mouse.pressed[static_cast<std::size_t>(MouseButton::middle)] && third.mouse.down.count() == 1);
    const platform::InputState fourth = input.poll();
    CHECK(fourth.mouse.moved_x == 0 && fourth.mouse.wheel == 0 && fourth.mouse.pressed.none() && fourth.mouse.down.count() == 1);

    for (wchar_t unit : {L'g', L'\r', L'\x0436', L'\xd83d', L'\xde97'}) input.letter(unit);
    CHECK(input.poll().typed == U"g\u0436\U0001f697");
    input.focus(false);
    CHECK(input.poll().keyboard.down.none() && input.poll().mouse.down.none());
}

} // namespace

void test_window()
{
    auto window = WindowsWindow::make({.title = "test_platform", .width = 640, .height = 360}, false);
    CHECK(window.ok());
    if (window.ok()) {
        test_sizes(**window);
        const std::unique_ptr<platform::Input> input = (*window)->make_input();
        SendMessageW((*window)->handle(), WM_SETFOCUS, 0, 0);
        CHECK((*window)->focused() && (*window)->poll().focus_changed);
        SendMessageW((*window)->handle(), WM_CHAR, L'x', 0);
        CHECK(input->poll().typed == U"x");
        SendMessageW((*window)->handle(), WM_KILLFOCUS, 0, 0);
        CHECK(!(*window)->focused());
        window.value().reset();                         // the input may live longer
        CHECK(input->poll().typed.empty());
    }
    test_input();

    const auto monitors = platform::list_monitors();
    CHECK(!monitors.empty());
    for (const auto &m : monitors) std::printf("monitor %s: %dx%d at %d,%d, %.2f Hz, scale %.2f%s\n", m.name.c_str(), m.width, m.height, m.left, m.top, m.refresh, m.scale, m.primary ? ", primary" : "");
}
