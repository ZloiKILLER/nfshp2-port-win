// Photo Mode (CMake HP2_DEBUGCAM, on by default: a trial build first, in the playable build since 2026-12-02), the user's design of 2026-12-02:
// a row of the pause menu after View Replay (pcmenu.cpp, photo_row_*), the world stays paused, no HUD, hints at the bottom only,
// the music stopped as in the pause (it played at half till 2026-12-03, the user's word), distance with limits, the other views those of the replays; not with two players. With Extras > Cockpit View
// since 2026-12-04, never at the cockpit's view (in_car_pov). Keys and gamepad (window.cpp hands them in), and the mouse. Screenshots: PNG, in the profile's folder's
// "screenshots" (the user, same day). Then (the user, the same evening, with ProStreet's photo mode as the example): the hints
// as the main menu's Help and Back are, no bar, named by what they do (Back, Rotate, Zoom In, Zoom Out, Change Camera, Effect, Filter, Take
// Photo, Hide Controls); the mouse presses them and turns the camera; effects: the game's own of its cheats (its render modes),
// and filters of the photograph's.
//
// The game's parts (retail SLUS_203.62):
// - Player (player 1 of a race of one: debugcam.cpp): +36 the drive camera's POV (a byte; CycleDriveCameraPOVIndex 0x1786d0
//   (player, index) gives the next that the car has), +200 the camera mover, +764 looking back. Player::ChangeCameraMover 0x176ae8
//   (player, type, 0): 1 DriveCameraMover (POV +36, then +124 from +764), 4 OrbitCarCameraMover; it does nothing when the mover
//   is of that type already. A drive mover reads the POV of its player each frame.
// - The race is paused: RaceCoordinator (gp - 22216) state 6. IsGameFlowPaused (0x1680b8) is that test alone. MainLoop updates
//   the cameras every pass (UpdateCameraMovers 0x15ef28), but OrbitCarCameraMover::Update (0x158298) returns at once while paused:
//   here it is called once a frame with the state seen as another for that call. DriveCameraMover::Update has no such test and
//   runs with the world's step 0 (its eye rebuilt from the POV every frame; look-back easing frozen: +124 wanted, +128 now).
// - The views of the replays (ReplayScreen::ChangeCameraMover 0x1ec540, its table 0x32a888): 0 "TV", the track's highlight
//   cameras (DemoCameraCoordinator, 0x19a440), and 1..3 a DriveCameraMover at the chase, looking back and the bumper, which are
//   the race's own views. The user, 2026-12-02 (after a build with those three): "I do not need the race's views, I want the
//   replays' views": so the views after the orbit are the track's cameras, as TV mode builds them (DemoCameraCoordinator::Update
//   0x19a4b8): the list at 0x310370 (+0 the count, +4 on an item each), CameraDataItems made from an item by 0x19b6b0 (+0 the
//   kind: 0 TrackCarCameraMover 0x159130, 1 the mover 0x158800, 2 the mover 0x159d08; +56 the track's direction it is for;
//   +68 the points, +72 the triangles' count, +76 the triangles of the zone where the car must be: WillLookGood 0x19a9d0),
//   kept only when no car is within 5 m of it and 0x1044c8 (camera, car) does not refuse it. TV mode shows one camera at a time,
//   the one whose zone the car is in; here the car stands still, so the views are the cameras nearest to it (in a zone first,
//   then by the distance to the zone), up to kTvMost, each tried as TV mode tries it.
// - The orbit's distance: +44 the radius now, +72 the radius wanted, +76 / +80 its greatest / least, +88 a multiplier of the wanted
//   radius a frame (1.0 exactly: none). Turning: +64 / +68 the turn and tilt speeds wanted (the JoyHandler's ±500), the tilt kept
//   above the road (pc_orbit_tilt).
// - The field of view, Camera (mover +24) +132, u16 (65536 a turn): the movers write theirs every frame, the orbit TweakOrbitFOV
//   (gp - 21696, 8000), the drive 13020 outside and 16384 on the bumper (DriveCameraMover::Update, 0x15df10 / 0x15df00). In the
//   replays' views the camera stands where it is: closer and farther are the lens's, written over the mover's own as the frame is
//   drawn (eDisplayFrame, native.cpp: pc_photo_before_draw). Not by gp - 21808 ("StopUpdating"), which keeps the movers' field of
//   view off the camera but also Camera::SetCameraMatrix (0x156d68) from moving it at all: with it set (the first build, 04:53) the
//   orbit was made and turned but the picture stayed the chase camera's (the user, 2026-12-02: "it is not the orbit").
#include "lan.h"
#include "photomode.h"
#include "photo_filters.h"
#include "pcmenu.h"
#include "pcconfig.h"
#include "pclang.h"
#include "ps2.h"
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <vector>
#include <string>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include "host.h"
#endif

u32 pc_debugcam_player1();          // debugcam.cpp
void pc_orbit_tilt(u32 mover);      // debugcam.cpp
void pc_photo_hints(const std::vector<PhotoHint> &hints);   // pcmenu.cpp: the hints, laid out at the picture's foot (none: hidden)
int pc_photo_hint_at(float x, float y, bool inside);        // pcmenu.cpp: the hint under the pointer, lit; -1 none
bool window_mouse(float &x, float &y, bool &left);          // window.cpp: the pointer in the 4:3 block's 512 x 448
int window_wheel();                                         // window.cpp: a notch of the wheel, up positive
void pc_photo_screens(int what);                            // pcmenu.cpp: the HUD's screens hidden (1), shown again (0)
std::string pc_profile_dir_now();                           // pcsettings.cpp: the profile's folder, empty with none
void native_photo_shot(const std::wstring &path);           // native_vk.cpp: the next picture as a PNG
bool native_photo_busy();                                   // native_vk.cpp: asked and not taken yet
void native_photo_cancel();                                 // native_vk.cpp: not taken yet, then none
void native_orbit_forget();                                 // game/orbit_guard.cpp: the orbit begins anew
// Where the orbit may go from where it was, clear of the ground: angles as the mover has them. tilted, zoomed: by the player's hand
void native_orbit_keep(u32 car, int turn, int &tilt, float &radius, bool tilted, bool zoomed);

const char *pc_photo_row_text() { return "Photo Mode"; }
const char *pc_photo_hint_name() { return "PC_PHOTO_HINT"; }       // the hints' objects (_0, _1, ...) of the letterbox screen (pcmenu.cpp)

static float rf(u32 a) { u32 w = LW(a); float f; memcpy(&f, &w, 4); return f; }
static void wf(u32 a, float f) { u32 w; memcpy(&w, &f, 4); SW(a, w); }
static u32 gp() { return g_pc_ctx->r[28].w[0]; }

enum { VIEW_ORBIT = 0 };                 // then the race's views the car has, then the track's cameras of g_tv[] (g_views)
// The views, in the order Change Camera goes round them (the user, 2026-12-02, after the track's cameras: "let us add the race's
// views too, the two behind the car and the bumper"): the orbit; the race's own DriveCameraMover at the POVs the car has, chase near
// (1), chase far (2), the bumper (0); the track's cameras. A POV is the car's when CycleDriveCameraPOVIndex (0x1786d0, with a drive
// mover on: it is asked as Photo Mode starts, before the orbit replaces it) gives it back as it is.
enum ViewKind { VK_ORBIT, VK_DRIVE, VK_TV };
struct ViewDef { int kind, arg; const char *name; };
static std::vector<ViewDef> g_views;
static const int kTvMost = 6;
static int g_tv[kTvMost], g_tv_count;   // the highlight cameras' numbers in the track's list
static u32 g_tv_mover;                  // the track camera's mover while one is the view
static u32 g_tv_fov;                    // its own field of view

// the orbit's distance (metres): the game's own is 5 from 1 to 1000; "a little closer and a little farther, with limits"
static const float kOrbitNear = 3.0f, kOrbitFar = 9.0f;
// the track's cameras: the lens from 0.6 (closer) to 1.25 (farther) of the camera's own field
static const float kLensClose = 0.6f, kLensWide = 1.25f;

static bool g_on, g_request;
static u32 g_player;
static int g_view;
static float g_lens = 1.0f;
static int g_saved_pov, g_saved_back;
static u32 g_fov_want;                  // the track's cameras and the race's views: their field of view with the lens, 0 in the orbit
static u32 g_fov_base;                  // the view's own field of view (the lens's 1.0)
static int g_view_kind = VK_ORBIT;
static bool g_hints = true;
static PhotoInput g_in, g_was;
static int g_shot_step, g_shot_wait;     // the screenshot: frames left with the hints away; -1 waiting for the picture

// Effects: the game's own render modes, those its cheats choose as a track loads (pcsettings.cpp, the Cheat Menu): Motion Blur 8,
// Black & White 9, Heavy Fog 10, R/C Car 11, Chrome Cars 12 (R/C Car only shown when the race itself is in it: the user,
// 2026-12-02, "take R/C Car out of the effects"). A mode is a list of the game's variables (and calls) that the
// Stomper (gp - 14932: +4 the values it overwrote, +8 the mode now) writes and gives back: Stomp 0x24bd20 (stomper, mode),
// Unstomp 0x24bcd0 (stomper). Here the race's mode is given back and another put on while Photo Mode is up, and the race's own
// stomped again as it ends. Filters: the photograph's own, over the view as the game's black and white is (native.cpp,
// native_post.frag mode 5), before the 2D: the hints keep their colours.
// Chrome Cars is the port's own here (the user, 2026-12-02: the cheat's chrome takes the cars' colours away, "let us make our own
// effect, not the cheat; keep the name"): the cheat's mode 12 sets the sphere map pass's ALPHA to (0 - 0) Ad + Cs, the map alone
// over the paint (its list at 0x31d6c0: 0x32f70c..0x32f71c to 2, 2, 1, 0, 0x80). Ours, kOwnChrome, is no mode of the game's: the
// race's pass as it is and then the map laid over the paint at a share of it, the colour kept (native_vk.cpp). The cheat's own
// stays in the list for a race that is in it, as R/C Car does.
// The port's own effects of 2026-12-02 (the user: "add all but Tilt-Shift", no sun flare): Film Grain and Letterbox, drawn in the
// filter's pass (native.cpp, HOOK_eAttachBlackAndWhite; native_post.frag mode 5), the game's render mode 0 under them; a filter goes
// with them (Letterbox and Cinematic). Depth of Field, Night Look and a Motion Blur a fifth stronger were tried the same day and
// taken out on the user's word. Black & White is a filter since then (the user: "it looks more logical there"): the game's own
// look (native_post.frag, the grey is the green), so it goes with an effect; the game's mode 9 is offered only when the race is in it.
// More the same day, chosen by the user from a sheet of previews on his own picture (work/nshots/photo_fx_ideas.png; Pixel Art,
// CRT and Fisheye declined): Chromatic Aberration (named Aberration: the hints' column has a width to keep), VHS, Comic, Light
// Leak, Polaroid (Comic and Polaroid out again on the user's word, 2026-12-02); and seven filters, Portra to Thermal.
static const int kOwnChrome = 100, kOwnGrain = 101, kOwnLetterbox = 102, kOwnAberration = 103, kOwnVhs = 104, kOwnComic = 105,
                 kOwnLeak = 106, kOwnPolaroid = 107;
static const struct { int mode; const char *name; } kEffects[] = {
    {0, "None"}, {8, "Motion Blur"}, {9, "Black & White"}, {10, "Heavy Fog"}, {11, "R/C Car"}, {kOwnChrome, "Chrome Cars"},
    {12, "Chrome Cars"}, {kOwnGrain, "Film Grain"}, {kOwnLetterbox, "Letterbox"}, {kOwnAberration, "Aberration"}, {kOwnVhs, "VHS"},
    {kOwnLeak, "Light Leak"}};
// (Vivid, Warm and Cold made way for Cinematic, Bleach Bypass and Cross Process on 2026-12-02: Display's Colours has the three)
static const int kEffectCount = (int)(sizeof kEffects / sizeof kEffects[0]);
static int g_effect, g_filter;
// Display > Advanced's Colours (pcsettings.cpp; native_grade.frag): its texts, here with the trial build's others
const char *pc_colour_text(int i)
{
    static const char *const t[6] = {"Colours", "Normal, Vivid (richer colours), Warm or Cold, all over.", "Normal", "Vivid", "Warm", "Cold"};
    return t[i >= 0 && i < 6 ? i : 2];
}
static int g_race_mode = -1;            // the race's own render mode as Photo Mode started; -1: no Stomper

// The pointer: a press on a hint is that hint's button (Zoom In and Zoom Out held as long as it is held); a press elsewhere and a
// drag turns the orbit; the wheel is the distance (the lens on a track's camera); with the hints hidden a click brings them back.
enum HintAct { ACT_BACK, ACT_ROTATE, ACT_IN, ACT_OUT, ACT_VIEW, ACT_EFFECT, ACT_FILTER, ACT_SHOT, ACT_HINTS };
static std::vector<int> g_hint_acts;    // the hints shown, by what each does
static bool g_mouse_was, g_dragging;
static int g_mouse_hint = -1;           // the hint pressed (its action), -1 none
static float g_mouse_x, g_mouse_y, g_drag_moved;

bool pc_photo_on() { return g_on; }
// the filter: Photo Mode's while it is open, else what the host of a LAN race has given everybody
int pc_photo_filter() { return g_on ? kPhotoFilters[g_filter].row : lan_race_filter(); }
bool pc_photo_chrome() { return g_on ? g_effect >= 0 && g_effect < kEffectCount && kEffects[g_effect].mode == kOwnChrome : lan_photo_effect() < 0; }
// the port's own effect drawn in the filter's pass (native_post.frag): 1 Film Grain, 2 Letterbox, 3 Aberration, 4 VHS, 5 Comic,
// 6 Light Leak, 0 none (5 Comic and 7 Polaroid were taken out)
int pc_photo_own_effect()
{
    if (!g_on) return std::max(lan_photo_effect(), 0);
    if (g_effect < 0 || g_effect >= kEffectCount) return 0;
    const int m = kEffects[g_effect].mode;
    return m >= kOwnGrain && m <= kOwnPolaroid ? m - kOwnGrain + 1 : 0;
}
bool pc_photo_pointer() { return g_on && g_hints && g_shot_step == 0; }
// The window's reading came since the start (window.cpp sends none while it waits for the menu's key to be let go, g_release): till then
// g_in is the start's empty one, and taken as "nothing held" it let the Enter that chose the row count as a fresh press of Take Photo
// (the user, 2026-12-03: "the camera first, standing a couple of seconds, then the hints": that photograph, its hints hidden and
// then its 4K picture read slowly; speed.log 03:52 "photo: on" then at once "screenshot taken")
static bool g_in_fresh;
void pc_photo_input(const PhotoInput &in) { g_in = in, g_in_fresh = true; }

static u32 mover_now() { return g_player ? LW(g_player + 200) : 0; }
static int mover_type() { const u32 m = mover_now(); return m ? (int)LW(m + 8) : -1; }

bool pc_photo_allowed()
{
    // (no replay: the pause opened in one has mode 7 before it, below. pc_replay_playing is not asked: it stays on a quarter of a
    // second after the replay, and the pause the pause's View Replay comes back to is laid out in that time: the row was grey)
    // (Cockpit View allowed since 2026-12-04, the user's word; its view is never one of Photo Mode's: in_car_pov below)
    if (pc_two_player_race() || lan_race()) return false;            // (a race on the LAN does not stop for one player)
    const u32 player = pc_debugcam_player1();
    const u32 mover = player ? LW(player + 200) : 0;
    // the player's own drive camera (not a zone's, not a debug one), and the pause opened from driving (mode 2), not from a zone
    // camera (3: ChangeCameraMover would drop the zone's movers) nor from the countdown (5: a Player with no mover there is the
    // game's cue for its countdown cameras, UpdateNonGameState 0x180e60); a review of 2026-12-02
    int pc_player_mode_before_menu(int port);   // pcmenu.cpp
    return mover && LW(mover + 8) == 1 && pc_player_mode_before_menu(0) == 2;
}

// the parts the pause has and Photo Mode changes: the HUD, the hints (filled in below)
static void photo_hud(bool hide);
static void photo_shot();
static void photo_hints_frame();

static void set_fov(u32 mover, u32 fov)
{
    const u32 cam = mover ? LW(mover + 24) : 0;
    if (cam) SH(cam + 132, (u16)fov);
}

static u32 stomper() { return LW(gp() - 14932); }
static void render_mode(int mode)
{
    const u32 s = stomper();
    if (!s || (int)LW(s + 8) == mode) return;
    if (LW(s + 8)) pc_call(0x24bcd0, s);               // Unstomp: the mode's variables as they were
    if (mode > 0 && mode <= 12) pc_call(0x24bd20, s, (u32)mode);
    fprintf(stderr, "photo: the game's render mode %d\n", mode);
}

// ---- the track's cameras --------------------------------------------------------------------------------------------
static u32 g_items, g_shake;            // CameraDataItems (176 bytes) and a CameraShake (560), guest memory kept
static const u32 kHighlights = 0x310370;

static u32 vfn(u32 obj, u32 slot, u32 &self)    // a virtual function of the mover's: its table at +40, (adjust, fn) pairs
{
    const u32 vt = LW(obj + 40);
    self = obj + (u32)(s32)(s16)LH(vt + slot);
    return LW(vt + slot + 4);
}
static void vcall(u32 obj, u32 slot, u32 a1 = 0)
{
    u32 self;
    const u32 fn = vfn(obj, slot, self);
    pc_call(fn, self, a1);
}
static void mover_delete(u32 m) { if (m) vcall(m, 8, 3); }         // its destructor, freeing (as the game deletes a mover)

// a call of six arguments (a0..a3, t0, t1)
static u32 call6(u32 fn, u32 a0, u32 a1, u32 a2, u32 a3, u32 t0, u32 t1)
{
    Ctx &c = *g_pc_ctx;
    Ctx saved = c;
    c.r[4].d[0] = sx32(a0), c.r[5].d[0] = sx32(a1), c.r[6].d[0] = sx32(a2), c.r[7].d[0] = sx32(a3);
    c.r[8].d[0] = sx32(t0), c.r[9].d[0] = sx32(t1);
    c.r[29].d[0] -= 0x200;
    ps2_call(c, fn);
    const u32 r = c.r[2].w[0];
    c = saved;
    return r;
}

// The guest blocks Photo Mode needs (CameraDataItems, a CameraShake, the pause screen's name), taken as the game starts
// (pcmenu.cpp, HOOK___17FlailerScreenList): pc_keep's room, or the heap when that is full; never in a race, where a block of the
// heap left behind trips the game's own check as the race ends (0x168ea0: a green screen and a second's wait). (A review of
// 2026-12-02: they were taken on the first use, in a race.)
static u32 g_pause_name;
void pc_photo_boot()
{
    if (g_items) return;
    g_items = pc_keep(256), g_shake = pc_keep(576);
    g_pause_name = pc_keep(16);
    const char *s = "Pause Menu";
    for (u32 i = 0; i <= strlen(s); i++) SB(g_pause_name + i, (u8)s[i]);
}

static bool items_of(int i)
{
    if (!g_items) return false;
    if (i < 0 || i >= (int)LW(kHighlights)) return false;
    pc_call(0x19b6b0, g_items, LW(kHighlights + 4 + 4 * (u32)i));
    return true;
}

// the mover's Update once, the race seen as not paused for it (they all return at once in a pause)
static void mover_update(u32 m)
{
    const u32 rc = LW(gp() - 22216), was = rc ? LW(rc) : 0;
    if (rc) SW(rc, 2);
    vcall(m, 16);
    if (rc) SW(rc, was);                    // (as it was, not 6 whatever it was: a review of 2026-12-02)
}

// the track camera i, built as DemoCameraCoordinator::Update builds it; 0 when TV mode would refuse it here
static u32 tv_make(int i, u32 car)
{
    if (!items_of(i)) return 0;
    const u32 view = LW(g_player + 24) < 10 ? LW(g_player + 24) : 1;
    u32 m = 0;
    switch (LW(g_items)) {
    case 0:
        for (u32 k = 0; k < 560; k += 4) SW(g_shake + k, 0);
        SW(g_shake + 40, 2);
        m = pc_call(0x2577c0, 1136, 0x2b51a8, 0, 16);
        if (m) m = call6(0x159130, m, view, car, g_items, g_shake, 1);
        break;
    case 1:
        m = pc_call(0x2577c0, 1116, 0x2b51c0, 0, 16);
        if (m) m = pc_call(0x158800, m, view, car, g_items);
        break;
    case 2:
        m = pc_call(0x2577c0, 412, 0x2b51d8, 0, 16);
        if (m) m = pc_call(0x159d08, m, view, g_items, car);
        break;
    }
    if (!m) return 0;
    vcall(m, 104);
    mover_update(m);
    // refused as TV mode refuses: a car within 5 m of the camera, or 0x1044c8 says no
    const u32 cam = LW(m + 24);
    bool ok = cam != 0;
    const u32 world = LW(gp() - 22120);
    for (u32 c = world ? LW(world) : 0; ok && c && c != world; c = LW(c)) {
        const float dx = rf(cam + 64) - rf(c + 96), dy = rf(cam + 68) - rf(c + 100), dz = rf(cam + 72) - rf(c + 104);
        if (std::sqrt(dx * dx + dy * dy + dz * dz) < 5.0f) ok = false;
    }
    if (ok && pc_call(0x1044c8, cam, car)) ok = false;
    if (!ok) {
        mover_delete(m);
        return 0;
    }
    vcall(m, 96);
    return m;
}

// the cameras for this place: the car in their zone first, then the nearest zones; each tried once
static void tv_find()
{
    g_tv_count = 0;
    const u32 car = LW(g_player + 4);
    const int n = (int)LW(kHighlights);
    if (!car || n <= 0 || n > 4096) return;
    const float cx = rf(car + 96), cy = rf(car + 100);
    const bool way = LW(0x31a898 + 12) == 1, reverse = pc_call(0x133420, car) != 0;
    struct Cand { int i; float d; };
    std::vector<Cand> all;
    for (int i = 0; i < n; i++) {
        if (!items_of(i)) continue;
        if (((way != reverse) ? 1 : 0) == (LW(g_items + 56) == 0 ? 1 : 0)) continue;   // the other direction's (as FindGoodLookingHighlightCamera)
        float d = 1e30f;
        if (pc_call(0x19a9d0, 0, g_items, car)) d = 0.0f;              // WillLookGood (it takes the car's +96 itself)
        else {
            const u32 pts = LW(g_items + 68), tris = LW(g_items + 76), nt = LW(g_items + 72);
            for (u32 t = 0; t < nt && t < 256; t++)
                for (u32 k = 0; k < 3; k++) {
                    const u32 at = pts + 8 * LW(tris + 16 * t + 4 * k);
                    const float dx = rf(at) - cx, dy = rf(at + 4) - cy;
                    d = std::min(d, std::sqrt(dx * dx + dy * dy));
                }
        }
        if (d < 200.0f) all.push_back({i, d});
    }
    std::sort(all.begin(), all.end(), [](const Cand &a, const Cand &b) { return a.d < b.d; });
    for (const Cand &c : all) {
        if (g_tv_count >= kTvMost) break;
        const u32 m = tv_make(c.i, car);
        if (!m) continue;
        mover_delete(m);
        g_tv[g_tv_count++] = c.i;
    }
    fprintf(stderr, "photo: %d of the track's %d cameras near the car (%zu within 200 m)\n", g_tv_count, n, all.size());
}

static void tv_drop()
{
    mover_delete(g_tv_mover);
    g_tv_mover = 0;
    g_fov_want = 0;
}

// The orbit as it was left for a track's camera, given back when the views come round to it again (the user, 2026-12-02: "the
// first view's last angle should stay where I stopped after switching views", for this Photo Mode only): a new mover is made each
// time (0x176ae8), so its turn (+48), tilt (+50) and radius wanted (+72: OrbitCarCameraMover::Update takes the radius, +44, from
// it every frame, in the limits +76 / +80) are kept here. Forgotten as Photo Mode starts.
static struct { bool kept; u16 turn, tilt; float radius; } g_orbit_was;

// Extras > Cockpit View with Photo Mode (the user, 2026-12-04: "unblock it, but the debug camera must never show the view from the
// dashboard; Photo Mode always opens on a view where the car is whole"). The dash is drawn and the body left out only by the
// Camera's +448 / +444, and the one that sets +448 is DriveCameraMover::Update (0x15df10 on: cleared, then 1 for a POV of type
// INCAR not looking back). Every other mover clears both as it is made (OrbitCarCameraMover 0x157e48, the track's 0x158800 / 0x159130,
// TrackFly 0x159d08 through Enable) or puts its own +32 / +36 there on Enable (0x1577d8: 0 for the debug ones), unless gp - 21808 is set,
// which Photo Mode never does. So the dash is seen only through a drive mover at an INCAR POV: Photo Mode opens on the orbit, its race
// views are only POVs that Player::IsCameraPOVInCar (0x178808: the drive mover's GetPOV of Player +36 is INCAR) says no to, and each
// frame a drive mover found at the cockpit is put back to the orbit (frame()). The POV the race had (3, the cockpit) is given back
// as Photo Mode ends, as before.
static bool in_car_pov(int pov)
{
    const u32 p = g_player;
    if (!p || mover_type() != 1) return false;
    const u8 was = LB(p + 36);
    SB(p + 36, (u8)pov);
    const bool in_car = pc_call(0x178808, p) != 0;
    SB(p + 36, was);
    return in_car;
}

// the views this car and this place have (see g_views): the player's drive mover is on as this runs
static void views_find()
{
    g_views.clear();
    g_views.push_back({VK_ORBIT, 0, "the orbit"});
    static const struct { int pov; const char *name; } kRace[3] = {{1, "chase near"}, {2, "chase far"}, {0, "the bumper"}};
    const bool drive = mover_type() == 1;
    for (const auto &r : kRace)
        if (drive && (int)pc_call(0x1786d0, g_player, (u32)r.pov) == r.pov && !in_car_pov(r.pov))
            g_views.push_back({VK_DRIVE, r.pov, r.name});
    tv_find();
    for (int i = 0; i < g_tv_count; i++) g_views.push_back({VK_TV, i, "a track's camera"});
    fprintf(stderr, "photo: %zu views (%zu of the race's)\n", g_views.size(), g_views.size() - 1 - (size_t)g_tv_count);
}

// What the race's camera has gathered as it follows the car (DriveCameraMover): how it lags behind the car's turns and its speed. The game
// makes the mover anew when it comes back from another one, straight behind the car with none of it, and the camera would swing out again.
static struct {
    u32 car = 0;                            // 0: nothing kept
    u32 turns[9], speed[25];                // +144 LastCarYaw .. TouchingGroundFactor, +892 CamLastAccel .. CamAdjustMultiplier
} g_follow_was;
static void follow_keep(u32 mover)
{
    g_follow_was.car = 0;
    if (!mover || LW(mover + 8) != 1) return;
    g_follow_was.car = LW(mover + 112);
    memcpy(g_follow_was.turns, host(mover + 144), sizeof g_follow_was.turns);
    memcpy(g_follow_was.speed, host(mover + 892), sizeof g_follow_was.speed);
}
static void follow_give(u32 mover)
{
    if (!mover || LW(mover + 8) != 1 || !g_follow_was.car || LW(mover + 112) != g_follow_was.car) return;
    memcpy(host(mover + 144), g_follow_was.turns, sizeof g_follow_was.turns);
    memcpy(host(mover + 892), g_follow_was.speed, sizeof g_follow_was.speed);
}

// The orbit goes round the car wherever the ground is: under a slope beside the road, and at its lowest and nearest 11 cm over the asphalt,
// which the picture's lower edge cuts. What OrbitCarCameraMover::Update is about to add (its speeds, +56 / +60, brought nearer to those wanted
// by +96 at most; the radius times +88) is worked out before it, and the tilt and the radius it starts from are set so that it ends clear.
static void orbit_keep(u32 m, bool tilted, bool zoomed)
{
    const auto nearer = [&](u32 now, u32 wanted) {
        const int from = (int)LW(m + now), to = (int)LW(m + wanted), most = (int)LW(m + 96);
        return to > from ? (to - from > most ? from + most : to) : from - to > most ? from - most : to;
    };
    const int turn = (int)LH(m + 48) + nearer(56, 64), rise = nearer(60, 68), tilt = (int)(s16)LH(m + 50) + rise;
    const float radius = std::clamp(rf(m + 72) * rf(m + 88), rf(m + 80), rf(m + 76));
    int kept = tilt;
    float at = radius;
    native_orbit_keep(LW(g_player + 4), turn, kept, at, tilted, zoomed);
    if (kept != tilt) SH(m + 50, (u16)(kept - rise));
    if (at != radius) wf(m + 72, at), wf(m + 88, 1.0f);
}

static void view_build(int view)
{
    const u32 p = g_player;
    if (const u32 old = mover_now(); old && LW(old + 8) == 4)
        g_orbit_was = {true, (u16)LH(old + 48), (u16)LH(old + 50), rf(old + 72)};
    tv_drop();
    const ViewDef v = view >= 0 && view < (int)g_views.size() ? g_views[(size_t)view] : ViewDef{VK_ORBIT, 0, "the orbit"};
    g_view_kind = v.kind;
    g_lens = 1.0f;
    g_fov_base = 0;
    if (v.kind == VK_DRIVE) {
        // the race's view: the POV (the drive mover reads it every frame), not looking back, the race's own mover (made anew from the
        // orbit or a track's camera, with that POV); its field of view the mover's own, 13020 behind the car and 16384 on the bumper
        // (DriveCameraMover::Update), the lens over it as the track's cameras have it
        // The mover's own POV is its +120 (DriveCameraMover::Update reads it there, not Player +36; set by its ctor from +36, by
        // SetPOVIndex 0x15c520, and by CycleDriveCameraPOVIndex): so both are set, each switch, by the game's setter. Only 1, 2 and 0,
        // whatever Extras > Hood Camera is (the user, 2026-12-04: "only three views, two behind and the bumper"): the hood is
        // +120 = 4 (pcsettings.cpp), never written here.
        SB(p + 36, (u8)v.arg);
        SW(p + 764, 0);
        if (mover_type() != 1) pc_call(0x176ae8, p, 1, 0);
        if (const u32 m = mover_now(); m && LW(m + 8) == 1) {
            follow_give(m);
            pc_call(0x15c520, m, (u32)v.arg);
            wf(m + 124, 0.0f), wf(m + 128, 0.0f);
        }
        g_fov_base = v.arg == 0 ? 16384 : 13020;
        g_fov_want = g_fov_base;
        return;
    }
    if (v.kind == VK_ORBIT) {
        pc_call(0x176ae8, p, 4, 0);
        const u32 m = mover_now();
        if (!m || LW(m + 8) != 4) return;
        wf(m + 76, kOrbitFar), wf(m + 80, kOrbitNear);
        wf(m + 88, 1.0f);
        if (g_orbit_was.kept) {
            SH(m + 48, g_orbit_was.turn), SH(m + 50, g_orbit_was.tilt);
            wf(m + 72, std::clamp(g_orbit_was.radius, kOrbitNear, kOrbitFar));
        }
        return;
    }
    // a track camera: the player's own mover goes (as in a replay, where the players have none), the camera's takes the view
    if (mover_now()) pc_call(0x176ae8, p, 0, 0);
    g_tv_mover = tv_make(g_tv[v.arg], LW(p + 4));
    const u32 cam = g_tv_mover ? LW(g_tv_mover + 24) : 0;
    g_tv_fov = cam ? LH(cam + 132) : 0;
    g_fov_base = g_tv_fov;
    g_fov_want = g_tv_fov;
}

static void enter()
{
    if (g_on || !pc_photo_allowed()) return;
    {   // (asked from the pause menu a frame ago: the race must still be paused)
        const u32 rc = LW(gp() - 22216);
        if (!rc || LW(rc) != 6) return;
    }
    g_player = pc_debugcam_player1();
    g_saved_pov = LB(g_player + 36);
    g_saved_back = (int)LW(g_player + 764);
    g_on = true;
    g_view = VIEW_ORBIT;
    g_orbit_was.kept = false;
    native_orbit_forget();
    g_hints = true;
    g_shot_step = 0;
    g_in = PhotoInput(), g_in_fresh = false;
    g_was.back = g_was.view = g_was.shot = g_was.hints = g_was.effect = g_was.filter = true;    // what chose the row is still held: a press counts once let go
    g_race_mode = stomper() ? (int)LW(stomper() + 8) : -1;
    g_effect = 0;
    for (int i = 0; i < kEffectCount; i++)
        if (kEffects[i].mode == g_race_mode) g_effect = i;
    g_filter = 0;
    g_mouse_was = true, g_dragging = false, g_mouse_hint = -1;     // (the click that chose the row)
    pc_call(0x14cc78, 0, 0);                // ChangeToScreen(none): the pause menu goes, the race stays paused
    g_fov_want = 0;
    g_tv_mover = 0;
    views_find();                           // (the race's views asked while the drive mover is still on)
    follow_keep(mover_now());
    view_build(VIEW_ORBIT);
    photo_hud(true);                        // (the music: left as the pause has it, stopped)
    fprintf(stderr, "photo: on (POV %d, looking back %d)\n", g_saved_pov, g_saved_back);
}


static void leave(bool to_menu)
{
    if (!g_on) return;
    g_on = false;
    // (left by another way, the race gone: its Player is no more, nothing of it is touched; a review of 2026-12-02)
    const u32 p = pc_racing() ? g_player : 0;
    if (p) {
        SB(p + 36, (u8)g_saved_pov);
        SW(p + 764, (u32)g_saved_back);
        tv_drop();
        if (mover_type() != 1) pc_call(0x176ae8, p, 1, 0);
        if (const u32 m = mover_now()) {
            // (a drive mover left from Photo Mode's own views keeps their POV at +120: the race's, the cockpit's or the hood's, again)
            follow_give(m);
            if (LW(m + 8) == 1) pc_call(0x15c520, m, (u32)g_saved_pov);
            wf(m + 124, g_saved_back ? 1.0f : 0.0f), wf(m + 128, g_saved_back ? 1.0f : 0.0f);
        }
    }
    g_fov_want = 0;
    if (g_race_mode >= 0) render_mode(g_race_mode);    // the race's own effect again
    g_filter = 0;
    if (g_shot_step) native_photo_cancel(), g_shot_step = 0;
    photo_hud(false);
    if (to_menu && g_pause_name) pc_call(0x14cc78, g_pause_name, 0);     // (pc_photo_boot)
    fprintf(stderr, "photo: off\n");
}

static bool edge(bool now, bool was) { return now && !was; }


static void frame()
{
    if (g_request) {
        g_request = false;
        enter();
    }
    if (!g_on) return;
    const u32 rc = LW(gp() - 22216);
    if (!pc_racing() || !rc || LW(rc) != 6 || !g_player) {     // the race went on or away by another way: nothing to go back to
        leave(false);
        return;
    }
    // never the cockpit's view (in_car_pov) nor the hood's: a drive mover at a POV other than 0..2 (its own +120, which Update
    // goes by) or at an INCAR one, however it came, goes back to the orbit
    if (mover_type() == 1 && (LW(mover_now() + 120) > 2 || pc_call(0x178808, g_player))) {
        g_view = VIEW_ORBIT;
        view_build(VIEW_ORBIT);
        fprintf(stderr, "photo: the cockpit's view refused, the orbit again\n");
    }
    PhotoInput in = g_in;
    if (!g_in_fresh) in.back = in.view = in.shot = in.hints = in.effect = in.filter = true;     // (as held: no press yet)
    // the pointer (window.cpp, the 4:3 block's 512 x 448): the hint under it lit; a press on one is its button, elsewhere a drag turns
    float mx = g_mouse_x, my = g_mouse_y;
    bool held = false;
    const bool inside = window_mouse(mx, my, held);
    const int over = pc_photo_hint_at(mx, my, inside && pc_photo_pointer());
    const int over_act = over >= 0 && over < (int)g_hint_acts.size() ? g_hint_acts[(size_t)over] : -1;
    bool click[ACT_HINTS + 1] = {};
    float drag_x = 0, drag_y = 0;
    if (held && !g_mouse_was && inside) {
        g_mouse_hint = over_act;
        g_dragging = over_act < 0;
        g_drag_moved = 0;
    } else if (held && g_dragging) {
        drag_x = mx - g_mouse_x, drag_y = my - g_mouse_y;
        g_drag_moved += std::fabs(drag_x) + std::fabs(drag_y);
    } else if (!held && g_mouse_was) {
        if (g_mouse_hint >= 0 && g_mouse_hint == over_act) click[g_mouse_hint] = true;
        if (g_dragging && g_drag_moved < 3.0f && !g_hints) click[ACT_HINTS] = true;     // a click on the bare picture: the hints back
        g_mouse_hint = -1, g_dragging = false;
    }
    if (held && g_mouse_hint == ACT_IN) in.closer = true;
    if (held && g_mouse_hint == ACT_OUT) in.farther = true;
    g_mouse_was = held;
    if (inside) g_mouse_x = mx, g_mouse_y = my;
    const int wheel = window_wheel();          // up: closer

    if (edge(in.back, g_was.back) || click[ACT_BACK]) {
        g_was = in;
        leave(true);
        return;
    }
    if ((edge(in.view, g_was.view) || click[ACT_VIEW]) && g_views.size() > 1) {
        g_view = (g_view + 1) % (int)g_views.size();
        view_build(g_view);
        pc_call(0x16e038, 3);               // MakeFrontendSound: a step
        const ViewDef &v = g_views[(size_t)g_view];
        if (v.kind == VK_TV) fprintf(stderr, "photo: view the track's camera %d (%s)\n", g_tv[v.arg], g_tv_mover ? "made" : "NOT made");
        else fprintf(stderr, "photo: view %s (mover type %d)\n", v.name, mover_type());
    }
    if ((edge(in.effect, g_was.effect) || click[ACT_EFFECT]) && g_race_mode >= 0) {
        do g_effect = (g_effect + 1) % kEffectCount;     // R/C Car and the cheat's chrome are not offered (the user, 2026-12-02),
        while ((kEffects[g_effect].mode == 9 || kEffects[g_effect].mode == 11 || kEffects[g_effect].mode == 12) && g_race_mode != kEffects[g_effect].mode);   // unless the race is in it (Black & White is a filter)
        render_mode(kEffects[g_effect].mode >= kOwnChrome ? 0 : kEffects[g_effect].mode);     // (the port's own: none of the game's)
        fprintf(stderr, "photo: effect %s\n", kEffects[g_effect].name);
        pc_call(0x16e038, 3);
    }
    if (edge(in.filter, g_was.filter) || click[ACT_FILTER]) {
        g_filter = (g_filter + 1) % kPhotoFilterCount;
        pc_call(0x16e038, 3);
        fprintf(stderr, "photo: filter %d (%s)\n", g_filter, kPhotoFilters[g_filter].name);
    }
    if (edge(in.hints, g_was.hints) || click[ACT_HINTS]) g_hints = !g_hints;
    const bool shot = edge(in.shot, g_was.shot) || click[ACT_SHOT];
    g_was = in;

    const u32 m = mover_now();
    if (g_view_kind == VK_ORBIT && m && LW(m + 8) == 4) {
        SW(m + 64, (u32)(s32)std::lround(-in.turn_x * 500.0f));    // right: the angle goes down (the JoyHandler's 46)
        SW(m + 68, (u32)(s32)std::lround(-in.turn_y * 500.0f));    // up: the camera rises (48)
        // a drag: the turn (+48) and the tilt (+50) moved by it at once (a screen's width about 250 degrees), the picture taken by the
        // pointer and carried: across as the keys' Left for a drag to the right (the first build had it as Right, and the user found
        // it "not logical", 2026-12-02), down as Up, which it was already
        if (drag_x != 0.0f || drag_y != 0.0f) {
            SH(m + 48, (u16)((int)LH(m + 48) + (int)std::lround(drag_x * 90.0f)));
            SH(m + 50, (u16)((int)(s16)LH(m + 50) - (int)std::lround(drag_y * 90.0f)));
        }
        // closer and farther at the debug camera's own pace: its JoyHandler's two multipliers (events 50 and 51)
        const float a = rf(gp() - 31260), b = rf(gp() - 31256);
        const float in_by = a < b ? a : b, out_by = a < b ? b : a;
        const bool sane = in_by > 0.5f && in_by < 1.0f && out_by > 1.0f && out_by < 1.5f;
        wf(m + 88, in.closer == in.farther ? 1.0f : in.closer ? (sane ? in_by : 0.98f) : (sane ? out_by : 1.02f));
        if (wheel) {                        // the wheel: the radius wanted (+72), a tenth a notch, in the limits
            float r = rf(m + 72) * std::pow(0.9f, (float)wheel);
            r = r < kOrbitNear ? kOrbitNear : r > kOrbitFar ? kOrbitFar : r;
            wf(m + 72, r);
        }
        pc_orbit_tilt(m);
        // (a drag that goes across is never quite level: the height is meant where it goes more up or down than that)
        const bool tilted = std::fabs(drag_y) > std::fabs(drag_x) || std::fabs(in.turn_y) > std::fabs(in.turn_x);
        orbit_keep(m, tilted, in.closer != in.farther || wheel);
        const u32 state = LW(rc);
        SW(rc, 2);                          // (IsGameFlowPaused: not this once)
        pc_call(0x158298, m);               // OrbitCarCameraMover::Update: the camera, its field of view (TweakOrbitFOV)
        SW(rc, state);
        g_fov_want = 0;
    } else if (g_tv_mover || g_view_kind == VK_DRIVE) {
        if (g_tv_mover) mover_update(g_tv_mover);       // (the car stands: the camera settles where TV mode would put it)
        if (in.closer != in.farther) g_lens *= in.closer ? 0.99f : 1.01f;
        if (wheel) g_lens *= std::pow(0.94f, (float)wheel);
        g_lens = g_lens < kLensClose ? kLensClose : g_lens > kLensWide ? kLensWide : g_lens;
        g_fov_want = g_fov_base ? (u32)std::lround(g_fov_base * g_lens) : 0;
    }
    if (shot) photo_shot();
    photo_hints_frame();
}

// eDisplayFrame (native.cpp): after the movers wrote theirs, before the views are drawn
void pc_photo_before_draw()
{
    if (!g_on || !g_fov_want) return;
    if (g_tv_mover) set_fov(g_tv_mover, g_fov_want);
    else if (g_view_kind == VK_DRIVE && mover_type() == 1) set_fov(mover_now(), g_fov_want);     // over the drive mover's own
}

void pc_photo_request()
{
    static bool tied;
    if (!tied) pc_on_frame(frame), tied = true;
    g_request = true;
}

// ---- the parts the pause has and Photo Mode changes ----------------------------------------------------------------------
static void photo_hud(bool hide)
{
    if (!hide) pc_photo_hints(std::vector<PhotoHint>());
    pc_photo_screens(hide ? 1 : 0);
}

// The screenshot: the hints go for a few frames (the picture drawn after this frame may still be one from before), then the
// next picture is taken (native_vk.cpp) and the hints come back once it is copied. The file: <profile>\screenshots\HP2 <date>
// <time>.png, the game's folder's screenshots\ when there are no profiles.
static void photo_shot()
{
    if (g_shot_step) return;
    g_shot_step = 3;
}

static std::wstring shot_path()
{
    namespace fs = std::filesystem;
    fs::path dir;
    const std::string profile = pc_profile_dir_now();
    if (!profile.empty()) {
        dir = fs::path(profile);
    } else {
#ifdef _WIN32
        wchar_t exe[1024] = {};
        GetModuleFileNameW(nullptr, exe, 1024);
        dir = fs::path(exe).parent_path();
#else
        dir = fs::path(host_exe_dir());         // Android: the app's own folder
#endif
    }
    dir /= "screenshots";
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    const int ms = (int)(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm tm = {};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    wchar_t name[96];
    swprintf(name, 96, L"HP2 %04d-%02d-%02d %02d-%02d-%02d-%03d.png", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
             tm.tm_sec, ms);
    return (dir / name).wstring();
}

// The hints (the user: "back, closer, farther, change view"; and rotate, the screenshot, hiding them; then "more human names of the
// buttons", the action's own words): the game's help characters, drawn as the menus' buttons of the device in use (window.cpp
// takes the same): Triangle back, the left stick (the arrows) rotating, in the orbit alone, R1 zoom in, L1 zoom out, Circle the
// camera, L2 the effect, R2 the filter, Cross the photograph, Square the hints.
static void hint_add(std::vector<PhotoHint> &hints, int act, int col, int row, char icon, const std::string &label,
                     std::vector<std::string> alts = {})
{
    PhotoHint h;
    h.col = col, h.row = row, h.icon = icon, h.label = label, h.alts = std::move(alts);
    hints.push_back(std::move(h));
    g_hint_acts.push_back(act);
}

// An effect's or a filter's hint, "Effect: Sepia", in the language in use: the frame's words with the name in them, and None as a
// line of its own (its word takes the noun's gender: "Effet : aucun", where the menus' None is "Aucune")
static std::string photo_named(const char *frame, const char *none, const char *name)
{
    if (!strcmp(name, "None")) return tr(none);
    std::string s = tr(frame);
    const size_t at = s.find("%s");
    return at == std::string::npos ? s + " " + tr(name) : s.replace(at, 2, tr(name));
}

// The grid (the user, 2026-12-02: "the buttons aligned and the text neat"), by what the hints are about, a column each: the camera's
// moves (Rotate, Zoom In, Zoom Out), what the picture is (Change Camera, Effect, Filter), and the mode's own (Take Photo, Hide
// Controls, Back), so that Back stands in the corner as in the menus. A hint that is not there now leaves its slot empty.
static void photo_hints_frame()
{
    const std::vector<PhotoHint> none;
    if (g_shot_step > 0) {
        pc_photo_hints(none);
        if (--g_shot_step == 0) {
            native_photo_shot(shot_path());
            g_shot_step = -1, g_shot_wait = 0;
        }
        return;
    }
    if (g_shot_step < 0) {
        if (native_photo_busy() && ++g_shot_wait < 120) {
            pc_photo_hints(none);
            return;
        }
        g_shot_step = 0;
        if (native_photo_busy()) {          // (not taken in two seconds: given up, no shutter; a review of 2026-12-02)
            native_photo_cancel();
            fprintf(stderr, "photo: the screenshot was not taken (given up)\n");
        } else {
            pc_call(0x16e038, 5);           // MakeFrontendSound: a select, for the shutter
            fprintf(stderr, "photo: screenshot taken\n");
        }
    }
    g_hint_acts.clear();
    if (!g_hints) {
        pc_photo_hints(none);
        return;
    }
    // the words in the language in use (pclang.h; tools/recomp/make_lang.py has them), made again each frame as a change of
    // language in the pause's Options comes back here
    std::vector<std::string> effects, filters;
    for (const auto &e : kEffects) effects.push_back(photo_named("Effect: %s", "Effect: None", e.name));
    for (const auto &f : kPhotoFilters) filters.push_back(photo_named("Filter: %s", "Filter: None", f.name));
    std::vector<PhotoHint> hints;
    if (g_view_kind == VK_ORBIT) hint_add(hints, ACT_ROTATE, 0, 0, '\x90', tr("Rotate"));
    hint_add(hints, ACT_IN, 0, 1, '\x8b', tr("Zoom In"));
    hint_add(hints, ACT_OUT, 0, 2, '\x8a', tr("Zoom Out"));
    if (g_views.size() > 1) hint_add(hints, ACT_VIEW, 1, 0, '\x89', tr("Change Camera"));
    if (g_race_mode >= 0) hint_add(hints, ACT_EFFECT, 1, 1, '\x8c', effects[(size_t)g_effect], effects);
    hint_add(hints, ACT_FILTER, 1, 2, '\x8d', filters[(size_t)g_filter], filters);
    hint_add(hints, ACT_SHOT, 2, 0, '\x86', tr("Take Photo"));
    hint_add(hints, ACT_HINTS, 2, 1, '\x88', tr("Hide Controls"));
    hint_add(hints, ACT_BACK, 2, 2, '\x87', tr("Back"));
    pc_photo_hints(hints);
}
