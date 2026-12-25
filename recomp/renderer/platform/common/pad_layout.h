// Gamepads that say only "button 3, axis 5": which of ours each of them is, by the make of the pad.
#pragma once
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "platform/input.h"

namespace platform {

enum class PadAxis : std::uint8_t { x, y, z, turn_x, turn_y, turn_z };
inline constexpr int kPadAxisCount = 6;

struct PadReport {                                      // one report of a pad as its own description names things
    std::bitset<32> buttons;                            // the first one is bit 0
    std::array<std::optional<float>, kPadAxisCount> axes;               // 0..1 over the range the pad says it has; down and right positive
    int hat = -1;                                       // eighths of a turn from up, to the right; -1: let go
};

struct PadMake {
    PadKind kind = PadKind::unknown;
    std::string name;
};
PadMake pad_make(int vendor, int product);

// Fills buttons, sticks and triggers; id, name, kind and `pressed` are left alone.
void lay_out_pad(const PadReport &report, PadKind kind, GamepadState &pad);

// Sony's pads on the air send reports their description says nothing about once some program has asked for them. None: not such a report.
std::optional<PadReport> read_long_sony_report(std::span<const std::uint8_t> bytes);

} // namespace platform
