// What the window's messages say about keyboard, mouse and gamepads, gathered until the program asks (Input::poll).
// The keyboard and the mouse are read raw: keys by their place, the mouse by its own counts and not by the pointer's.
#pragma once
#include <atomic>
#include <cstdint>
#include <vector>

#include "platform/input.h"
#include "platform/windows/hid_pads.h"
#include "platform/windows/system.h"
#include "platform/windows/xinput_pads.h"

namespace platform {

class RawInput {
public:
    explicit RawInput(HWND window);
    ~RawInput();
    RawInput(const RawInput &) = delete;
    RawInput &operator=(const RawInput &) = delete;

    // From the window's procedure, on the thread of the window.
    void message(HRAWINPUT input);                      // WM_INPUT
    void key(const RAWKEYBOARD &keyboard);
    void mouse(const RAWMOUSE &mouse);
    void device_changed(WPARAM what, HANDLE device);    // WM_INPUT_DEVICE_CHANGE
    void something_plugged_in();                        // WM_DEVICECHANGE
    void letter(wchar_t unit);                          // WM_CHAR
    void focus(bool on);

    const InputState &poll();
    void rumble(int pad, const Rumble &strength);

private:
    HWND window_;
    std::atomic<int> next_id_ = 1;
    HidPads hid_;
    XInputPads xinput_;
    InputState gathered_, given_;
    std::vector<std::uint64_t> block_;                  // of the last WM_INPUT, aligned for its structure
    wchar_t first_half_ = 0;                            // of a letter that comes in two
    LONG absolute_x_ = 0, absolute_y_ = 0;              // the last place told by a pointer that has no counts (a pen, a remote desktop)
    bool has_absolute_ = false;
    bool focused_ = false;
};

} // namespace platform
