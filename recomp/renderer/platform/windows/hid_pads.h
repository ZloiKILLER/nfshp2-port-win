// Gamepads the system knows only as HID devices: Sony's, Nintendo's and nameless ones. Their reports come as window messages.
// Pads that XInput serves are left to xinput_pads.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "platform/common/pad_layout.h"
#include "platform/input.h"
#include "platform/windows/system.h"

namespace platform {

class HidPads {
public:
    HidPads();
    ~HidPads();
    HidPads(const HidPads &) = delete;
    HidPads &operator=(const HidPads &) = delete;

    void came(HANDLE device, int id);                   // of WM_INPUT_DEVICE_CHANGE; `id` for it if it is a pad
    void went(HANDLE device);
    void report(HANDLE device, std::span<const std::uint8_t> reports, std::size_t report_size);
    bool knows(HANDLE device) const;

    void add_states(std::vector<GamepadState> &pads);   // and begins to gather `pressed` anew
    void let_go();                                      // the window is not in front: nothing is held

private:
    struct Device;
    Device *find(HANDLE device) const;
    std::vector<std::unique_ptr<Device>> devices_;
};

} // namespace platform
