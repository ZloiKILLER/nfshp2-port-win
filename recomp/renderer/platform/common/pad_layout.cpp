#include "platform/common/pad_layout.h"

#include <algorithm>
#include <format>
#include <utility>

namespace platform {
namespace {

constexpr int kSony = 0x054c, kNintendo = 0x057e, kMicrosoft = 0x045e;

using Order = std::array<std::pair<int, PadButton>, 14>;

// The order most makers follow, Sony's: square, cross, circle, triangle, L1, R1, L2, R2, share, options, L3, R3, PS, touchpad.
constexpr Order kCommonOrder = {{{0, PadButton::west}, {1, PadButton::south}, {2, PadButton::east}, {3, PadButton::north},
                                 {4, PadButton::left_shoulder}, {5, PadButton::right_shoulder}, {8, PadButton::back}, {9, PadButton::start},
                                 {10, PadButton::left_stick}, {11, PadButton::right_stick}, {12, PadButton::guide}, {13, PadButton::touchpad},
                                 {-1, PadButton::south}, {-1, PadButton::south}}};
// B, A, Y, X, L, R, ZL, ZR, minus, plus, left stick, right stick, home, capture. By place, as all buttons here: B is the lowest.
constexpr Order kNintendoOrder = {{{0, PadButton::south}, {1, PadButton::east}, {2, PadButton::west}, {3, PadButton::north},
                                   {4, PadButton::left_shoulder}, {5, PadButton::right_shoulder}, {8, PadButton::back}, {9, PadButton::start},
                                   {10, PadButton::left_stick}, {11, PadButton::right_stick}, {12, PadButton::guide}, {-1, PadButton::south},
                                   {-1, PadButton::south}, {-1, PadButton::south}}};

float axis(const PadReport &r, PadAxis a, float otherwise) { return r.axes[static_cast<std::size_t>(a)].value_or(otherwise); }
bool has(const PadReport &r, PadAxis a) { return r.axes[static_cast<std::size_t>(a)].has_value(); }
float stick(float from_0_to_1) { return std::clamp(from_0_to_1 * 2.0f - 1.0f, -1.0f, 1.0f); }

float byte_axis(std::uint8_t b) { return static_cast<float>(b) / 255.0f; }

} // namespace

PadMake pad_make(int vendor, int product)
{
    if (vendor == kSony) {
        if (product == 0x0ce6) return {PadKind::playstation, "DualSense"};
        if (product == 0x0df2) return {PadKind::playstation, "DualSense Edge"};
        if (product == 0x05c4 || product == 0x09cc) return {PadKind::playstation, "DualShock 4"};
        return {PadKind::playstation, "PlayStation controller"};
    }
    if (vendor == kNintendo) return {PadKind::nintendo, product == 0x2009 ? "Switch Pro Controller" : "Nintendo controller"};
    if (vendor == kMicrosoft) return {PadKind::xbox, "Xbox controller"};
    return {PadKind::unknown, std::format("Gamepad {:04x}:{:04x}", vendor, product)};
}

void lay_out_pad(const PadReport &r, PadKind kind, GamepadState &pad)
{
    const bool nintendo = kind == PadKind::nintendo;
    pad.down.reset();
    auto press = [&pad](PadButton b, bool on) {
        if (on) pad.down.set(static_cast<std::size_t>(b));
    };
    for (const auto &[bit, button] : nintendo ? kNintendoOrder : kCommonOrder)
        if (bit >= 0) press(button, r.buttons[static_cast<std::size_t>(bit)]);
    if (r.hat >= 0 && r.hat < 8) {
        press(PadButton::up, r.hat == 7 || r.hat <= 1);
        press(PadButton::right, r.hat >= 1 && r.hat <= 3);
        press(PadButton::down, r.hat >= 3 && r.hat <= 5);
        press(PadButton::left, r.hat >= 5);
    }

    pad.left_x = stick(axis(r, PadAxis::x, 0.5f));
    pad.left_y = -stick(axis(r, PadAxis::y, 0.5f));
    // The right stick is Z and its turn where there are both, else the turns about X and Y; what is left over are the triggers.
    const bool right_on_z = !nintendo && has(r, PadAxis::z) && has(r, PadAxis::turn_z);
    pad.right_x = stick(axis(r, right_on_z ? PadAxis::z : PadAxis::turn_x, 0.5f));
    pad.right_y = -stick(axis(r, right_on_z ? PadAxis::turn_z : PadAxis::turn_y, 0.5f));
    pad.left_trigger = r.buttons[6] ? 1.0f : 0.0f;
    pad.right_trigger = r.buttons[7] ? 1.0f : 0.0f;
    if (right_on_z && has(r, PadAxis::turn_x) && has(r, PadAxis::turn_y)) {
        pad.left_trigger = axis(r, PadAxis::turn_x, 0);
        pad.right_trigger = axis(r, PadAxis::turn_y, 0);
    }
}

std::optional<PadReport> read_long_sony_report(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < 14) return std::nullopt;
    const bool dualsense = bytes[0] == 0x31, dualshock = bytes[0] == 0x11;
    if (!dualsense && !dualshock) return std::nullopt;
    const std::span<const std::uint8_t> from = bytes.subspan(dualsense ? 2 : 3);
    PadReport r;
    auto put = [&](PadAxis a, std::size_t at) { r.axes[static_cast<std::size_t>(a)] = byte_axis(from[at]); };
    put(PadAxis::x, 0);
    put(PadAxis::y, 1);
    put(PadAxis::z, 2);
    put(PadAxis::turn_z, 3);
    // The triggers stand before the buttons in the DualSense's report and after them in the DualShock's.
    put(PadAxis::turn_x, dualsense ? 4 : 7);
    put(PadAxis::turn_y, dualsense ? 5 : 8);
    const std::size_t buttons = dualsense ? 7 : 4;
    const int first = from[buttons];
    r.hat = (first & 15) < 8 ? first & 15 : -1;
    const unsigned long long bits = static_cast<unsigned>(first >> 4) | static_cast<unsigned>(from[buttons + 1]) << 4 |
                                    static_cast<unsigned>(from[buttons + 2] & 3) << 12;
    r.buttons = std::bitset<32>(bits);
    return r;
}

} // namespace platform
