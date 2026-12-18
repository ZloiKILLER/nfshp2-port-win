// Pause > Options > Display > Field of View: the angle of the two views behind the car, Narrow 0.9, Normal 1.0 or Wide 1.1 of the
// game's (hp2.ini [camera] fov, percent). After FusionFix's slider for Underground (ThirteenAG's NFSUnderground.FusionFix,
// Camera.ixx and Shared/NFS/FieldOfView.hpp: a factor on the driving cameras' angle, the horizontal kept within 150 degrees).
// The user, 2026-12-11: tried in a build of its own, then narrowed to the views behind the car and the three choices, and taken in.
// The row is pcmenu.cpp's.
//
// The views are DriveCameraMover's; its POV index (+120, as Player +36: 0 the bumper, 1 and 2 behind the car, 3 the cockpit,
// 4 the hood, pcsettings.cpp) picks them: 1 and 2 only, looking back from them too (the same camera turned). Update (0x15c880)
// writes the camera's angle (Camera, the mover's +24: +132, u16, 65536 a turn) anew every frame, 13020 behind the car (0x15df10),
// unless gp-21808 is set (the camera held: Photo Mode's lens, the zone cameras). The factor goes on after it, in
// HOOK_DriveCameraUpdate (pcplatform.cpp). The angle the frame began with is kept: a frame whose Update wrote nothing (the angle
// still the one put here) is given the same, so the factor never goes on twice.
//
// The angle is the 4:3 picture's width; the port widens the picture keeping its height (native_narrow: the tangent of the half
// across times the screen's aspect / (4/3)), so 16384 is 90 degrees across on 4:3 and 106 on 16:9. The widest angle is the one
// whose half across has the tangent of 75 degrees (FusionFix's MaxHalfTangent); a view of two players is twice as wide for its
// height. An angle already wider than that (a factor below 1 never is) is left as it is.
#include "pcconfig.h"
#include "ps2.h"
#include <cmath>
#include <cstdio>

float native_narrow();                              // native.cpp: (4/3) / the picture's aspect, 1 on 4:3

static const u32 kCameraHeld = 0x3358f0 - 21808;   // Camera "StopUpdating": the movers write no angle
static const u32 kViewMode = 0x3358f0 - 24888;     // eGetCurrentViewMode's value: 3 the split screen
static u32 g_camera[2];                             // a player's camera as it was last widened here, its angle then, and the angle put
static u32 g_base[2];
static u32 g_put[2];
static bool g_other[2];                             // the player's view is not one behind the car: its angle the game's

// the row's three choices, percent of the game's angle
static const int kChoices[3] = {90, 100, 110};
int pc_fov_step(int percent, int dir)
{
    int i = percent < 100 ? 0 : percent > 100 ? 2 : 1;
    i += dir;
    return kChoices[i < 0 ? 0 : i > 2 ? 2 : i];
}

static u32 widened(u32 base)
{
    const int percent = g_cfg.fov;
    if (percent == 100 || base == 0) return base;
    float across = 1.0f / native_narrow();
    if (LW(kViewMode) == 3) across *= 2.0f;
    const float widest = 2.0f * atanf(3.7320508f / across) * 65536.0f / 6.2831853f;
    float want = (float)base * (float)percent / 100.0f;
    const float top = widest > (float)base ? widest : (float)base;
    if (want > top) want = top;
    if (want < 1.0f) want = 1.0f;
    return (u32)lroundf(want);
}

// after DriveCameraMover::Update: the camera's angle times the factor, in the two views behind the car
void pc_fov_apply(u32 mover, u32 player)
{
    const u32 cam = mover && player ? LW(mover + 24) : 0;
    if (!cam) return;
    const int p = (int)(LW(player + 8) & 1);
    const u32 pov = LW(mover + 120);
    g_other[p] = pov != 1 && pov != 2;
    if (g_other[p]) {                       // (Update has written the game's angle: left as it is)
        g_camera[p] = 0;
        return;
    }
    if (LW(kCameraHeld)) {                  // (someone else's angle: Photo Mode, the zone cameras)
        g_camera[p] = 0;
        return;
    }
    const u32 now = LH(cam + 132);
    const u32 base = g_camera[p] == cam && now == g_put[p] ? g_base[p] : now;
    const u32 v = widened(base);
    SH(cam + 132, (u16)v);
    static int told = -1;
    if (told != g_cfg.fov) told = g_cfg.fov, fprintf(stderr, "fov: x%.2f, the angle %u -> %u\n", g_cfg.fov / 100.0, base, v);
    g_camera[p] = cam, g_base[p] = base, g_put[p] = v;
}

// the setting changed (in the pause, where no Update runs): the cameras widened here get the new angle now
void pc_fov_changed()
{
    for (int p = 0; p < 2; p++) {
        const u32 cam = g_camera[p];
        if (!cam || g_other[p] || LW(kCameraHeld) || LH(cam + 132) != g_put[p]) continue;
        g_put[p] = widened(g_base[p]);
        SH(cam + 132, (u16)g_put[p]);
    }
}
