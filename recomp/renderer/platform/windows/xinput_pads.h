// Gamepads that speak XInput: Xbox pads and those that pretend to be one. They are asked on a thread of their own: a question about a pad
// that is not there, or that is just coming, can take the system long.
#pragma once
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "platform/input.h"

namespace platform {

class XInputPads {
public:
    explicit XInputPads(std::atomic<int> &next_id);
    ~XInputPads();                                      // the motors stand still after it
    XInputPads(const XInputPads &) = delete;
    XInputPads &operator=(const XInputPads &) = delete;

    void look_again();                                  // something was plugged in
    void hear(bool on);                                 // off: the window is not in front, nothing is held and no motor runs
    void add_states(std::vector<GamepadState> &pads);
    void rumble(int id, const Rumble &strength);

private:
    static constexpr int kPlaces = 4;
    struct Motors {
        unsigned short low = 0, high = 0;
        friend bool operator==(const Motors &, const Motors &) = default;
    };
    struct Place {
        std::optional<GamepadState> state;
        Motors wanted, running;
        double asked = -1;
    };
    void run();
    void ask(int place, double now);

    std::atomic<int> &next_id_;
    std::mutex lock_;                                   // places_
    std::array<Place, kPlaces> places_;
    std::atomic<bool> hears_ = true, look_ = true, end_ = false;
    std::thread thread_;
};

} // namespace platform
