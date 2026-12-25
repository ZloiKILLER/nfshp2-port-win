#include "platform/common/key_places.h"

#include <array>

namespace platform {
namespace {

using enum Key;

// By scan code (the first set), 0x00 to 0x58.
constexpr std::array<Key, 0x59> kPlain = {
    none, escape, n1, n2, n3, n4, n5, n6, n7, n8, n9, n0, minus, equals, backspace, tab,                                       // 00
    q, w, e, r, t, y, u, i, o, p, left_bracket, right_bracket, enter, left_ctrl, a, s,                                          // 10
    d, f, g, h, j, k, l, semicolon, quote, grave, left_shift, backslash, z, x, c, v,                                            // 20
    b, n, m, comma, period, slash, right_shift, pad_multiply, left_alt, space, caps_lock, f1, f2, f3, f4, f5,                  // 30
    f6, f7, f8, f9, f10, num_lock, scroll_lock, pad_7, pad_8, pad_9, pad_minus, pad_4, pad_5, pad_6, pad_plus, pad_1,          // 40
    pad_2, pad_3, pad_0, pad_period, print_screen, none, less, f11, f12,                                                       // 50
};

} // namespace

Key key_at(std::uint16_t code, bool extended)
{
    if (!extended) return code < kPlain.size() ? kPlain[code] : none;
    switch (code) {
    case 0x1c: return pad_enter;
    case 0x1d: return right_ctrl;
    case 0x35: return pad_divide;
    case 0x37: return print_screen;
    case 0x38: return right_alt;
    case 0x46: return pause;                            // with Ctrl held
    case 0x47: return home;
    case 0x48: return up;
    case 0x49: return page_up;
    case 0x4b: return left;
    case 0x4d: return right;
    case 0x4f: return end;
    case 0x50: return down;
    case 0x51: return page_down;
    case 0x52: return insert;
    case 0x53: return del;
    case 0x5b: return left_windows;
    case 0x5c: return right_windows;
    case 0x5d: return menu;
    default: return none;                               // among them the false shifts sent round the arrows
    }
}

} // namespace platform
