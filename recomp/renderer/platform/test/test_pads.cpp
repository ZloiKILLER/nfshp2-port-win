#include <array>

#include "core/testing.h"
#include "platform/common/key_places.h"
#include "platform/common/pad_layout.h"
#include "platform/test/parts.h"

using platform::GamepadState;
using platform::PadAxis;
using platform::PadButton;
using platform::PadKind;
using platform::PadReport;

namespace {

bool down(const GamepadState &s, PadButton b) { return s.down[static_cast<std::size_t>(b)]; }
void set(PadReport &r, PadAxis a, float v) { r.axes[static_cast<std::size_t>(a)] = v; }

} // namespace

void test_pads()
{
    CHECK(platform::pad_make(0x054c, 0x0ce6).kind == PadKind::playstation && platform::pad_make(0x057e, 0x2009).kind == PadKind::nintendo);
    CHECK(platform::pad_make(0x046d, 0xc216).kind == PadKind::unknown && platform::pad_make(0x046d, 0xc216).name == "Gamepad 046d:c216");

    GamepadState s;
    PadReport r;
    platform::lay_out_pad(r, PadKind::unknown, s);
    CHECK(s.down.none() && s.left_x == 0 && s.right_y == 0 && s.left_trigger == 0);
    set(r, PadAxis::x, 0);
    set(r, PadAxis::y, 0);
    set(r, PadAxis::z, 1);
    set(r, PadAxis::turn_z, 1);
    r.buttons.set(1);
    r.buttons.set(7);
    r.hat = 1;
    platform::lay_out_pad(r, PadKind::unknown, s);
    CHECK(s.left_x == -1 && s.left_y == 1 && s.right_x == 1 && s.right_y == -1);
    CHECK(down(s, PadButton::south) && down(s, PadButton::up) && down(s, PadButton::right) && !down(s, PadButton::down) && s.down.count() == 3);
    CHECK(s.right_trigger == 1 && s.left_trigger == 0);
    set(r, PadAxis::turn_x, 0.25f);                     // Sony's have triggers with a way to go
    set(r, PadAxis::turn_y, 0.5f);
    platform::lay_out_pad(r, PadKind::playstation, s);
    CHECK(s.left_trigger == 0.25f && s.right_trigger == 0.5f && s.right_x == 1);

    PadReport n;
    set(n, PadAxis::turn_x, 0);
    set(n, PadAxis::turn_y, 0);
    n.buttons.set(0);
    platform::lay_out_pad(n, PadKind::nintendo, s);
    CHECK(s.right_x == -1 && s.right_y == 1 && down(s, PadButton::south) && s.left_trigger == 0);

    std::array<std::uint8_t, 78> dualsense{};
    dualsense[0] = 0x31;
    dualsense[2] = 255;                                 // left stick to the right
    dualsense[3] = dualsense[4] = dualsense[5] = 127;
    dualsense[6] = 51;                                  // L2 a fifth
    dualsense[9] = 0x20 | 8;                            // cross, the hat let go
    dualsense[10] = 0x20;                               // options
    const auto long_report = platform::read_long_sony_report(dualsense);
    CHECK(long_report.has_value());
    if (long_report) platform::lay_out_pad(*long_report, PadKind::playstation, s);
    CHECK(s.left_x == 1 && std::abs(s.right_x) < 0.01f && core::testing::near(s.left_trigger, 0.2) && s.right_trigger == 0);
    CHECK(down(s, PadButton::south) && down(s, PadButton::start) && s.down.count() == 2);

    std::array<std::uint8_t, 78> dualshock{};
    dualshock[0] = 0x11;
    dualshock[3] = dualshock[4] = dualshock[5] = dualshock[6] = 127;
    dualshock[7] = 0x80 | 4;                            // triangle, down
    dualshock[8] = 0x01;                                // L1
    dualshock[11] = 255;                                // R2
    const auto other = platform::read_long_sony_report(dualshock);
    CHECK(other.has_value());
    if (other) platform::lay_out_pad(*other, PadKind::playstation, s);
    CHECK(down(s, PadButton::north) && down(s, PadButton::down) && down(s, PadButton::left_shoulder) && s.down.count() == 3 && s.right_trigger == 1);
    CHECK(!platform::read_long_sony_report(std::array<std::uint8_t, 64>{1}));
}

void test_keys()
{
    using enum platform::Key;
    CHECK(platform::key_at(0x11, false) == w && platform::key_at(0x1e, false) == a && platform::key_at(0x1f, false) == s && platform::key_at(0x20, false) == d);
    CHECK(platform::key_at(0x3b, false) == f1 && platform::key_at(0x58, false) == f12 && platform::key_at(0x01, false) == escape);
    CHECK(platform::key_at(0x49, true) == page_up && platform::key_at(0x51, true) == page_down && platform::key_at(0x49, false) == pad_9);
    CHECK(platform::key_at(0x2a, false) == left_shift && platform::key_at(0x2a, true) == none && platform::key_at(0x7f, false) == none);
    CHECK(platform::key_at(0x2c, false) == z && platform::key_at(0x39, false) == space && platform::key_at(0x45, false) == num_lock);
    CHECK(platform::key_at(0x02, false) == n1 && platform::key_at(0x14, false) == t && platform::key_at(0x2e, false) == c);
}
