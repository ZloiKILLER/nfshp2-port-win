// Keyboard, mouse and gamepads as they are. What a key does in the game is not decided here.
#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <string>
#include <vector>

namespace platform {

// Keys by their place on a US keyboard, so that WASD is one hand on every layout. The numbers are USB's (HID usage page 7).
enum class Key : std::uint8_t {
    none = 0,
    a = 4, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t, u, v, w, x, y, z,
    n1 = 30, n2, n3, n4, n5, n6, n7, n8, n9, n0,
    enter = 40, escape, backspace, tab, space, minus, equals, left_bracket, right_bracket, backslash,
    semicolon = 51, quote, grave, comma, period, slash, caps_lock,
    f1 = 58, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12,
    print_screen = 70, scroll_lock, pause, insert, home, page_up, del, end, page_down, right, left, down, up,
    num_lock = 83, pad_divide, pad_multiply, pad_minus, pad_plus, pad_enter, pad_1, pad_2, pad_3, pad_4, pad_5, pad_6, pad_7, pad_8, pad_9,
    pad_0, pad_period, less, menu,
    left_ctrl = 224, left_shift, left_alt, left_windows, right_ctrl, right_shift, right_alt, right_windows,
};

struct KeyboardState {
    std::bitset<256> down;                              // held now
    std::bitset<256> pressed;                           // went down since the last poll, even if it is up again
    bool is_down(Key k) const { return down[static_cast<std::size_t>(k)]; }
    bool was_pressed(Key k) const { return pressed[static_cast<std::size_t>(k)]; }
};

enum class MouseButton : std::uint8_t { left, right, middle, back, forward };

struct MouseState {
    float x = 0, y = 0;                                 // in the window, pixels from its top left
    float moved_x = 0, moved_y = 0;                     // by the hand since the last poll, counts of the mouse, whatever the pointer did
    float wheel = 0;                                    // notches since the last poll, away from the hand positive
    std::bitset<5> down, pressed;
    bool inside = false;                                // over the window
};

enum class PadButton : std::uint8_t {
    south, east, west, north,                           // A B X Y; cross, circle, square, triangle
    left_shoulder, right_shoulder, back, start, guide, left_stick, right_stick,
    up, right, down, left, touchpad, paddle_1, paddle_2, paddle_3, paddle_4,
};
inline constexpr int kPadButtonCount = 20;

enum class PadKind : std::uint8_t { unknown, xbox, playstation, nintendo };             // for its pictures and names only

struct GamepadState {
    int id = 0;                                         // the same while it stays plugged in; the first ever is 1
    std::string name;
    PadKind kind = PadKind::unknown;
    std::bitset<kPadButtonCount> down, pressed;
    float left_x = 0, left_y = 0, right_x = 0, right_y = 0;             // -1..1, right and up positive, the raw centre
    float left_trigger = 0, right_trigger = 0;          // 0..1
    bool can_rumble = false;
    bool has_trigger_motors = false;
};

struct WheelState {                                     // a steering wheel with pedals
    int id = 0;
    std::string name;
    float turn = 0;                                     // -1 full left .. 1 full right
    float throttle = 0, brake = 0, clutch = 0;          // 0..1
    std::bitset<64> down, pressed;
    bool has_force = false;
};

struct InputState {
    KeyboardState keyboard;
    MouseState mouse;
    std::vector<GamepadState> pads;                     // the plugged-in ones
    std::vector<WheelState> wheels;
    std::u32string typed;                               // letters typed since the last poll, by the player's layout
};

struct Rumble {                                         // 0..1 each
    float low = 0, high = 0;                            // the heavy and the light motor
    float left_trigger = 0, right_trigger = 0;
};

// Its own object so that a program without a window (tests, picture mode) has none.
class Input {
public:
    virtual ~Input() = default;
    // Call once a picture, after Window::poll. The state belongs to the caller's thread until the next call.
    virtual const InputState &poll() = 0;
    virtual void rumble(int pad, const Rumble &strength) = 0;           // until the next call for that pad
    virtual void wheel_force(int wheel, float strength) = 0;            // -1 pushes left .. 1 right
};

} // namespace platform
