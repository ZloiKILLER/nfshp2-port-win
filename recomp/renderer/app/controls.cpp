#include "app/controls.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

using platform::Key;
using platform::PadButton;

constexpr float kRadiansACount = 0.0018f;               // of the mouse, at a sensitivity of 1
constexpr float kDeadZone = 0.16f;                      // of a stick

// Nothing near the middle, then growing slowly at first: fine aim and fast turns with one stick.
float stick(float along, float across)
{
    const float reach = std::sqrt(along * along + across * across);
    if (reach <= kDeadZone) return 0;
    const float useful = std::min((reach - kDeadZone) / (1 - kDeadZone), 1.0f);
    return along / reach * useful * useful;
}

float pair(const platform::KeyboardState &k, Key more, Key less) { return (k.is_down(more) ? 1.0f : 0.0f) - (k.is_down(less) ? 1.0f : 0.0f); }
int pressed_pair(const platform::KeyboardState &k, Key more, Key less) { return (k.was_pressed(more) ? 1 : 0) - (k.was_pressed(less) ? 1 : 0); }

void read_keys(const platform::KeyboardState &k, Wishes &w)
{
    const bool shift = k.is_down(Key::left_shift) || k.is_down(Key::right_shift);
    const bool alt = k.is_down(Key::left_alt) || k.is_down(Key::right_alt);
    w.ahead += pair(k, Key::w, Key::s);
    w.right += pair(k, Key::d, Key::a);
    w.up += pair(k, Key::e, Key::q);
    w.turn_rate_left += pair(k, Key::left, Key::right);
    w.turn_rate_up += pair(k, Key::up, Key::down);
    w.fast = w.fast || shift;
    w.slow = w.slow || k.is_down(Key::left_ctrl);
    w.speed_notches += static_cast<float>(pressed_pair(k, Key::equals, Key::minus) + pressed_pair(k, Key::pad_plus, Key::pad_minus));
    w.track += pressed_pair(k, Key::page_down, Key::page_up);
    if (k.was_pressed(Key::c)) w.car += shift ? -1 : 1;
    w.other_direction = k.was_pressed(Key::r);
    w.next_paint = k.was_pressed(Key::v);
    w.next_weather = k.was_pressed(Key::t);
    w.drive_first = k.was_pressed(Key::n1);
    w.drive_second = k.was_pressed(Key::n2);
    w.ride_along = k.was_pressed(Key::f);
    w.next_music = k.was_pressed(Key::m) && !shift;
    w.no_music = k.was_pressed(Key::m) && shift;
    w.help = k.was_pressed(Key::f1);
    w.keep_picture = k.was_pressed(Key::f12);
    w.window_mode = k.was_pressed(Key::f11) || (alt && k.was_pressed(Key::enter));
    w.escape = k.was_pressed(Key::escape);
}

void read_pad(const platform::GamepadState &p, Wishes &w)
{
    auto pressed = [&p](PadButton b) { return p.pressed[static_cast<std::size_t>(b)]; };
    auto down = [&p](PadButton b) { return p.down[static_cast<std::size_t>(b)]; };
    w.ahead += stick(p.left_y, p.left_x);
    w.right += stick(p.left_x, p.left_y);
    w.up += p.right_trigger - p.left_trigger;
    w.turn_rate_left -= stick(p.right_x, p.right_y);
    w.turn_rate_up += stick(p.right_y, p.right_x);
    w.fast = w.fast || down(PadButton::right_shoulder);
    w.slow = w.slow || down(PadButton::left_shoulder);
    w.speed_notches += (pressed(PadButton::up) ? 1.0f : 0.0f) - (pressed(PadButton::down) ? 1.0f : 0.0f);
    w.track += (pressed(PadButton::right) ? 1 : 0) - (pressed(PadButton::left) ? 1 : 0);
    w.car += pressed(PadButton::west) ? 1 : 0;
    w.next_weather = w.next_weather || pressed(PadButton::north);
    w.drive_first = w.drive_first || pressed(PadButton::south);
    w.ride_along = w.ride_along || pressed(PadButton::east);
    w.help = w.help || pressed(PadButton::start);
}

} // namespace

void Wishes::add(const Wishes &later)
{
    const float left = turn_left, high = turn_up, notches = speed_notches;
    const Wishes before = *this;
    *this = later;                                      // what is held: as it is now
    turn_left += left;
    turn_up += high;
    speed_notches += notches;
    track += before.track;
    car += before.car;
    other_direction = other_direction || before.other_direction;
    next_paint = next_paint || before.next_paint;
    next_weather = next_weather || before.next_weather;
    drive_first = drive_first || before.drive_first;
    drive_second = drive_second || before.drive_second;
    ride_along = ride_along || before.ride_along;
    next_music = next_music || before.next_music;
    no_music = no_music || before.no_music;
    help = help || before.help;
    keep_picture = keep_picture || before.keep_picture;
    window_mode = window_mode || before.window_mode;
    escape = escape || before.escape;
    click = click || before.click;
}

Wishes Wishes::part(int i, int steps) const
{
    Wishes w = *this;
    if (i > 0) {
        w = {};
        w.ahead = ahead, w.right = right, w.up = up;
        w.turn_rate_left = turn_rate_left, w.turn_rate_up = turn_rate_up;
        w.fast = fast, w.slow = slow;
    }
    w.turn_left = turn_left / static_cast<float>(steps);
    w.turn_up = turn_up / static_cast<float>(steps);
    return w;
}

Wishes read_wishes(const platform::InputState &input, bool mouse_looks, float sensitivity)
{
    Wishes w;
    read_keys(input.keyboard, w);
    for (const platform::GamepadState &pad : input.pads) read_pad(pad, w);
    for (float *held : {&w.ahead, &w.right, &w.up, &w.turn_rate_left, &w.turn_rate_up}) *held = std::clamp(*held, -1.0f, 1.0f);
    if (mouse_looks) {
        w.turn_left = -input.mouse.moved_x * kRadiansACount * sensitivity;
        w.turn_up = -input.mouse.moved_y * kRadiansACount * sensitivity;
    }
    w.speed_notches += input.mouse.wheel;
    w.click = input.mouse.inside && input.mouse.pressed[static_cast<std::size_t>(platform::MouseButton::left)];
    return w;
}

const std::vector<KeyLine> &key_list()
{
    static const std::vector<KeyLine> list = {
        {"W A S D, mouse", "fly"},
        {"E, Q", "up, down"},
        {"Shift, Ctrl", "fast, slow"},
        {"Wheel", "flying speed"},
        {"Page Down, Page Up", "next track, the one before"},
        {"R", "the track driven the other way"},
        {"T", "weather and time of day"},
        {"C", "next car in front of you (Shift: the one before)"},
        {"V", "its next paint"},
        {"1, 2", "a car drives along the road, a second one"},
        {"F", "fly along with it"},
        {"M", "next tune (Shift: no music)"},
        {"F11, Alt+Enter", "window or full screen"},
        {"F12", "keep this picture as a file"},
        {"F1", "this list"},
        {"Esc", "let the mouse go, then close"},
        {"Gamepad", "sticks and triggers fly, shoulders: slow, fast"},
        {"  cross", "left, right: tracks; up, down: flying speed"},
        {"  A B X Y", "drive, fly along, next car, weather"},
    };
    return list;
}

} // namespace app
