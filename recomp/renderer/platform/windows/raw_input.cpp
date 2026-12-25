#include "platform/windows/raw_input.h"

#include <array>
#include <cstddef>
#include <span>
#include <utility>

#include "core/log.h"
#include "platform/common/key_places.h"

namespace platform {
namespace {

std::size_t bit(MouseButton b) { return static_cast<std::size_t>(b); }

} // namespace

RawInput::RawInput(HWND window) : window_(window), xinput_(next_id_)
{
    // Desktop page: 2 mouse, 6 keyboard, 4 joystick, 5 gamepad. The pads that are there already are told as if they had just come.
    const std::array<RAWINPUTDEVICE, 4> wanted = {{{1, 2, 0, window}, {1, 6, 0, window}, {1, 4, RIDEV_DEVNOTIFY, window}, {1, 5, RIDEV_DEVNOTIFY, window}}};
    if (!RegisterRawInputDevices(wanted.data(), static_cast<UINT>(wanted.size()), sizeof(RAWINPUTDEVICE)))
        core::log_error("the keyboard and the mouse cannot be read (error {})", GetLastError());
    focus(GetForegroundWindow() == window);
}

RawInput::~RawInput()
{
    const std::array<RAWINPUTDEVICE, 4> nothing = {{{1, 2, RIDEV_REMOVE, nullptr}, {1, 6, RIDEV_REMOVE, nullptr}, {1, 4, RIDEV_REMOVE, nullptr},
                                                    {1, 5, RIDEV_REMOVE, nullptr}}};
    RegisterRawInputDevices(nothing.data(), static_cast<UINT>(nothing.size()), sizeof(RAWINPUTDEVICE));
}

void RawInput::message(HRAWINPUT input)
{
    UINT size = 0;
    if (GetRawInputData(input, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) return;
    block_.resize((size + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t));
    if (GetRawInputData(input, RID_INPUT, block_.data(), &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) return;
    const RAWINPUT &raw = *reinterpret_cast<const RAWINPUT *>(block_.data());
    switch (raw.header.dwType) {
    case RIM_TYPEKEYBOARD: key(raw.data.keyboard); break;
    case RIM_TYPEMOUSE: mouse(raw.data.mouse); break;
    case RIM_TYPEHID: {
        const RAWHID &hid = raw.data.hid;
        const std::size_t bytes = std::size_t{hid.dwSizeHid} * hid.dwCount;
        if (bytes <= size) hid_.report(raw.header.hDevice, std::span<const std::uint8_t>(hid.bRawData, bytes), hid.dwSizeHid);
        break;
    }
    default: break;
    }
}

void RawInput::key(const RAWKEYBOARD &k)
{
    if (k.MakeCode == KEYBOARD_OVERRUN_MAKE_CODE || k.VKey == 0xff) return;             // too many at once; the false shifts round E0 keys
    const bool released = (k.Flags & RI_KEY_BREAK) != 0;
    // Pause alone comes after E1, as a Ctrl
    const Key which = (k.Flags & RI_KEY_E1) != 0 ? Key::pause : key_at(static_cast<std::uint16_t>(k.MakeCode & 0x7f), (k.Flags & RI_KEY_E0) != 0);
    if (which == Key::none) return;
    const std::size_t at = static_cast<std::size_t>(which);
    KeyboardState &keyboard = gathered_.keyboard;
    if (!released && !keyboard.down[at]) keyboard.pressed.set(at);      // a held key repeats itself: that is no new press
    keyboard.down.set(at, !released);
}

void RawInput::mouse(const RAWMOUSE &m)
{
    MouseState &state = gathered_.mouse;
    if ((m.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) {
        const bool all_screens = (m.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
        const LONG x = MulDiv(m.lLastX, GetSystemMetrics(all_screens ? SM_CXVIRTUALSCREEN : SM_CXSCREEN), 65535);
        const LONG y = MulDiv(m.lLastY, GetSystemMetrics(all_screens ? SM_CYVIRTUALSCREEN : SM_CYSCREEN), 65535);
        if (has_absolute_) {
            state.moved_x += static_cast<float>(x - absolute_x_);
            state.moved_y += static_cast<float>(y - absolute_y_);
        }
        absolute_x_ = x;
        absolute_y_ = y;
        has_absolute_ = true;
    } else {
        state.moved_x += static_cast<float>(m.lLastX);
        state.moved_y += static_cast<float>(m.lLastY);
    }

    if ((m.usButtonFlags & RI_MOUSE_WHEEL) != 0) state.wheel += static_cast<float>(static_cast<SHORT>(m.usButtonData)) / WHEEL_DELTA;
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;          // raw buttons do not know what a left-handed player has set
    const MouseButton first = swapped ? MouseButton::right : MouseButton::left, second = swapped ? MouseButton::left : MouseButton::right;
    const struct {
        USHORT down, up;
        MouseButton button;
    } changes[] = {{RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP, first},
                   {RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_UP, second},
                   {RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP, MouseButton::middle},
                   {RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP, MouseButton::back},
                   {RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP, MouseButton::forward}};
    for (const auto &c : changes) {
        if ((m.usButtonFlags & c.down) != 0) {
            state.down.set(bit(c.button));
            state.pressed.set(bit(c.button));
        }
        if ((m.usButtonFlags & c.up) != 0) state.down.reset(bit(c.button));
    }
}

void RawInput::device_changed(WPARAM what, HANDLE device)
{
    if (what == GIDC_REMOVAL) {
        hid_.went(device);
    } else if (!hid_.knows(device)) {
        const int id = next_id_++;
        hid_.came(device, id);
    }
}

void RawInput::something_plugged_in() { xinput_.look_again(); }

void RawInput::letter(wchar_t unit)
{
    if (IS_HIGH_SURROGATE(unit)) {
        first_half_ = unit;
        return;
    }
    char32_t code = unit;
    if (IS_LOW_SURROGATE(unit)) {
        if (first_half_ == 0) return;
        code = 0x10000u + ((static_cast<char32_t>(first_half_) - 0xd800u) << 10) + (static_cast<char32_t>(unit) - 0xdc00u);
    }
    first_half_ = 0;
    if (code >= 0x20 && code != 0x7f) gathered_.typed.push_back(code);  // Enter and Backspace are keys, not letters
}

void RawInput::focus(bool on)
{
    focused_ = on;
    xinput_.hear(on);
    if (on) return;
    // The releases will go to another window: nothing is held from here on.
    gathered_ = {};
    hid_.let_go();
    has_absolute_ = false;
}

const InputState &RawInput::poll()
{
    POINT at{};
    RECT client{};
    if (GetCursorPos(&at) && ScreenToClient(window_, &at) && GetClientRect(window_, &client)) {
        gathered_.mouse.x = static_cast<float>(at.x);
        gathered_.mouse.y = static_cast<float>(at.y);
        gathered_.mouse.inside = focused_ && PtInRect(&client, at) != FALSE;
    }
    given_ = std::move(gathered_);
    gathered_ = {};
    gathered_.keyboard.down = given_.keyboard.down;
    gathered_.mouse.down = given_.mouse.down;
    given_.pads.clear();
    xinput_.add_states(given_.pads);
    hid_.add_states(given_.pads);
    return given_;
}

void RawInput::rumble(int pad, const Rumble &strength) { xinput_.rumble(pad, strength); }

} // namespace platform
