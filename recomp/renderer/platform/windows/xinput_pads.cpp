#include "platform/windows/xinput_pads.h"

#include <algorithm>
#include <bit>
#include <format>
#include <utility>

#include "core/log.h"
#include "platform/clock.h"
#include "platform/windows/fine_wait.h"
#include "platform/windows/system.h"

#include <xinput.h>

namespace platform {
namespace {

constexpr double kEmptyPlaceEvery = 2.0;                // seconds between questions about a place that has no pad

constexpr std::pair<WORD, PadButton> kButtons[] = {
    {XINPUT_GAMEPAD_A, PadButton::south}, {XINPUT_GAMEPAD_B, PadButton::east}, {XINPUT_GAMEPAD_X, PadButton::west},
    {XINPUT_GAMEPAD_Y, PadButton::north}, {XINPUT_GAMEPAD_LEFT_SHOULDER, PadButton::left_shoulder},
    {XINPUT_GAMEPAD_RIGHT_SHOULDER, PadButton::right_shoulder}, {XINPUT_GAMEPAD_BACK, PadButton::back},
    {XINPUT_GAMEPAD_START, PadButton::start}, {XINPUT_GAMEPAD_LEFT_THUMB, PadButton::left_stick},
    {XINPUT_GAMEPAD_RIGHT_THUMB, PadButton::right_stick}, {XINPUT_GAMEPAD_DPAD_UP, PadButton::up},
    {XINPUT_GAMEPAD_DPAD_RIGHT, PadButton::right}, {XINPUT_GAMEPAD_DPAD_DOWN, PadButton::down}, {XINPUT_GAMEPAD_DPAD_LEFT, PadButton::left},
};

// Taken when it is there: a program that cannot find it still runs, without these pads.
struct XInput {
    decltype(&XInputGetState) get_state = nullptr;
    decltype(&XInputSetState) set_state = nullptr;
    XInput()
    {
        const HMODULE library = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) return;
        get_state = std::bit_cast<decltype(get_state)>(GetProcAddress(library, "XInputGetState"));
        set_state = std::bit_cast<decltype(set_state)>(GetProcAddress(library, "XInputSetState"));
    }
};
const XInput &xinput()
{
    static const XInput functions;
    return functions;
}

float stick(SHORT v) { return std::max(-1.0f, static_cast<float>(v) / 32767.0f); }
unsigned short motor(float v) { return static_cast<unsigned short>(std::clamp(v, 0.0f, 1.0f) * 65535.0f); }

void read(const XINPUT_GAMEPAD &from, GamepadState &to)
{
    const auto before = to.down;
    to.down.reset();
    for (const auto &[bit, button] : kButtons)
        if ((from.wButtons & bit) != 0) to.down.set(static_cast<std::size_t>(button));
    to.pressed |= to.down & ~before;
    to.left_x = stick(from.sThumbLX);
    to.left_y = stick(from.sThumbLY);
    to.right_x = stick(from.sThumbRX);
    to.right_y = stick(from.sThumbRY);
    to.left_trigger = static_cast<float>(from.bLeftTrigger) / 255.0f;
    to.right_trigger = static_cast<float>(from.bRightTrigger) / 255.0f;
}

} // namespace

XInputPads::XInputPads(std::atomic<int> &next_id) : next_id_(next_id) { thread_ = std::thread([this] { run(); }); }

XInputPads::~XInputPads()
{
    end_ = true;
    thread_.join();
}

void XInputPads::look_again() { look_ = true; }
void XInputPads::hear(bool on) { hears_ = on; }

void XInputPads::run()
{
    if (!xinput().get_state || !xinput().set_state) {
        core::log_warning("xinput1_4.dll is not there: no Xbox gamepads");
        return;
    }
    while (!end_) {
        const double now = now_seconds();
        const bool look = look_.exchange(false);
        for (int place = 0; place < kPlaces; ++place) {
            const std::size_t p = static_cast<std::size_t>(place);
            bool there, due;
            {
                std::lock_guard hold(lock_);
                there = places_[p].state.has_value();
                due = look || places_[p].asked < 0 || now - places_[p].asked > kEmptyPlaceEvery;
            }
            if (there || due) ask(place, now);
        }
        fine_wait(0.002);
    }
    for (DWORD place = 0; place < kPlaces; ++place) {
        XINPUT_VIBRATION still{};
        if (places_[place].running != Motors{}) xinput().set_state(place, &still);
    }
}

void XInputPads::ask(int place, double now)
{
    XINPUT_STATE state{};
    const bool there = xinput().get_state(static_cast<DWORD>(place), &state) == ERROR_SUCCESS;
    const bool hears = hears_;
    Motors wanted;
    bool turn_motors = false;
    {
        std::lock_guard hold(lock_);
        Place &p = places_[static_cast<std::size_t>(place)];
        p.asked = now;
        if (!there) {
            if (p.state) core::log_info("gamepad {} is gone", p.state->id);
            p = {.asked = now};
            return;
        }
        if (!p.state) {
            GamepadState fresh;
            fresh.id = next_id_++;
            fresh.name = std::format("Xbox controller {}", place + 1);
            fresh.kind = PadKind::xbox;
            fresh.can_rumble = true;
            core::log_info("gamepad {}: {}", fresh.id, fresh.name);
            p.state = std::move(fresh);
        }
        read(hears ? state.Gamepad : XINPUT_GAMEPAD{}, *p.state);
        if (!hears) p.state->pressed.reset();
        wanted = hears ? p.wanted : Motors{};
        turn_motors = wanted != p.running;
        p.running = wanted;
    }
    if (turn_motors) {
        XINPUT_VIBRATION v{wanted.low, wanted.high};
        xinput().set_state(static_cast<DWORD>(place), &v);
    }
}

void XInputPads::add_states(std::vector<GamepadState> &pads)
{
    std::lock_guard hold(lock_);
    for (Place &p : places_)
        if (p.state) {
            pads.push_back(*p.state);
            p.state->pressed.reset();
        }
}

void XInputPads::rumble(int id, const Rumble &strength)
{
    std::lock_guard hold(lock_);
    for (Place &p : places_)
        if (p.state && p.state->id == id) p.wanted = {motor(strength.low), motor(strength.high)};
}

} // namespace platform
