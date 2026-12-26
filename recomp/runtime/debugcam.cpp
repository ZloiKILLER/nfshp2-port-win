// The developers' debug cameras on the keyboard (CMake HP2_DEBUGCAM, on by default: in the playable build since 2026-12-02).
//
// What the game has (the retail code, SLUS_203.62):
// - Player::ChangeDebugCameraJoyHandler (0x178540), on event 45 CHANGE_DEBUG_CAMERA of the second controller port (Select in every
//   layout). Player::SetInputMode ties it in modes 2 (racing) and 4 (the AI's demo) with one player. It does nothing while the word at
//   gp - 23080 (0x32fec8) is 0, which is all the released game ever has there (LoadConfigItems 0x12faf0 writes it from the joylog, the
//   developers' input recording). Set, it cycles Player +200's camera mover, by its type (+8): CM_DRIVE 1 -> CM_ORBIT_CAR 4 ->
//   CM_DEBUG_WORLD 2 -> CM_TRACK_ROUTE_EDITOR 3 -> CM_DRIVE (table 0x2b3c70); in mode 4 CM_NONE 0 -> 4 -> 2 (0x2b3c60), with
//   RaceCoordinator::Suspend/ResumeDemoCameras. Player::ChangeCameraMover (0x176ae8) builds every debug mover on that same second
//   port (JoystickPort 1).
// - Their buttons are the scanner table's, every layout alike (layouts -1), so a DualShock 2 on port 2 in layout A's buttons:
//   OrbitCarCameraMover 46..54: D-pad orbit, L2 closer, L1 farther, R1 next car, R2 previous car, R3 follow the helicopter;
//   DebugWorldCameraMover 55..69: D-pad turn, Cross forward, Triangle back, Square left, Circle right, L1 up, L2 down, R1 turbo,
//   R2 super turbo, R3 / L3 jump forward / back (layouts A and 0x14 only), Start drops the player's car in front of the camera;
//   TrackRouteEditorCameraMover 74..91: left stick turn, right stick move (layouts A and 0x14), L1 / L2 up / down, R3 turbo,
//   D-pad, Triangle next route, R1 / R2 previous / next point, Start back to the point, Circle / Square the widths, Cross the point.
//
// What the port does: in a race of one player the second port is the keyboard's (the second gamepad is not heard there). With Extras >
// Debug Cameras on (off as it comes: the user, 2026-12-24, the release repo's issue #84) the word at gp - 23080 is set and Backspace is
// Select. While a debug camera is on (Player +200 of type 2, 3 or 4) the keyboard is the camera's and none of the car's (window_pad); a
// gamepad on port 1 still drives. With it off the word is the released game's 0 and Backspace is a key like any other (pc_car_key).
#include "pcmenu.h"
#include "pcconfig.h"
#include "ps2.h"
#include "lan.h"
#include <cstdio>

static u32 g_player1;           // player 1's Player, from Player::DetermineInputMode (pcmenu.cpp), every frame of a race

void pc_debugcam_player(u32 player) { g_player1 = player; }
u32 pc_debugcam_player1() { return pc_racing() && !pc_two_player_race() ? g_player1 : 0; }   // photomode.cpp

// the debug cameras' own race: one player racing (not a race of two, where the second port is the other player's)
static bool debugcam_race()
{
    if (!pc_racing() || pc_two_player_race()) {
        g_player1 = 0;
        return false;
    }
    return g_player1 != 0;
}

// The orbit camera's tilt kept above the road (the user, 2026-12-02: "limit its rotation in the first debug view, it must not go
// under the road"; for a photo mode later). OrbitCarCameraMover (its constructor 0x157e48): +50 the tilt now (u16, 65536 a turn),
// +52 the tilt it is brought to in its "approach" mode (+104), +60 the tilt's speed, +68 the speed wanted (the JoyHandler 0x1586c8:
// ±500 while Up / Down is held, ±300 in its slow mode), +96 the speed's step a frame (24). The constructor also writes a least and a
// greatest tilt, +84 0xc738 (-80 degrees) and +86 0xf8f4 (-10 degrees), and SetMin/MaxAngleV (0x15fb30, 0x15fb38) set them, but
// nothing in Update (0x158298) reads them: the tilt is added to without end, past the horizon and under the road. Negative is above
// the car (the constructor's own -19.4 degrees, the car selector's view from above). Clamped here once a frame, before Update: the
// speed outward is stopped at the limit, and the tilt held one step inside it, as Update will add that step again at most.
static const int kTiltLow = -2 * 65536 / 360;          // -2 degrees: just above the horizon, as low as a shot can go
static const int kTiltHigh = -89 * 65536 / 360;        // -89 degrees: nearly straight down

void pc_orbit_tilt(u32 mover)
{
    int step = (int)LW(mover + 96);
    if (step < 0 || step > 2000) step = 24;
    auto clamp = [&](u32 at, bool moving) {
        const int tilt = (s16)LH(mover + at);
        const int speed = moving ? (int)LW(mover + 60) : 0;
        if (tilt + speed > kTiltLow - step) {               // toward the road
            SH(mover + at, (u16)(kTiltLow - step));
            if (moving && speed > 0) SW(mover + 60, 0);
        } else if (tilt + speed < kTiltHigh + step) {       // over the top
            SH(mover + at, (u16)(kTiltHigh + step));
            if (moving && speed < 0) SW(mover + 60, 0);
        }
    };
    clamp(50, true);
    clamp(52, false);
}

// The type of player 1's camera mover (CM_DRIVE 1, CM_DEBUG_WORLD 2, CM_TRACK_ROUTE_EDITOR 3, CM_ORBIT_CAR 4; CM_NONE 0 in the AI's
// demo), -1 outside a race of one player. Sets the developers' word by Extras on the way: the game's own Select on port 2 then cycles them.
int pc_debugcam_frame()
{
    if (!debugcam_race()) return -1;
    const u32 gp = g_pc_ctx->r[28].w[0];
    const u32 on = lan_race() ? 0 : pc_debugcam_switched();          // (there are none in a race on the LAN)
    if (LW(gp - 23080) != on) {
        SW(gp - 23080, on);
        fprintf(stderr, "debugcam: the developers' debug cameras are %s\n", on ? "on (Backspace)" : "off");
    }
    if (lan_race()) return -1;
    const u32 mover = LW(g_player1 + 200);
    const int kind = mover ? (int)LW(mover + 8) : 0;
    if (kind == 4) pc_orbit_tilt(mover);
    static int was = -2;
    if (kind != was) fprintf(stderr, "debugcam: player 1's camera is type %d\n", kind);
    was = kind;
    return kind;
}

// a debug camera is on: the keyboard is the camera's, not the car's
bool pc_debugcam_on()
{
    if (!debugcam_race() || lan_race()) return false;
    const u32 mover = LW(g_player1 + 200);
    const u32 kind = mover ? LW(mover + 8) : 0;
    return kind >= 2 && kind <= 4;
}
