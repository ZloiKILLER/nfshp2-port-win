// window.cpp on Android (work/android/2026-12-16-android-part1-plan.md, Task 5 and 8): SDL's window instead of the Win32 one, included
// in window.cpp where the Win32 window's messages are, so that everything around it (the typing, the keyboard as a pad, the gamepads)
// is the same code as on Windows. The keys are kept as Windows' virtual keys (keymap_sdl.h) and answered by GetAsyncKeyState as
// Windows would (win_compat.h).
//
// One screen, always the whole of it: the rows that move or size the window are hidden on Android (pcsettings.cpp), and what they would
// call does nothing. The surface goes when the app goes behind another (Home, a call): window_surface_lost() says so to the renderer,
// which lets its swapchain go and makes it again when the app is back (native_vk.cpp).
#include <SDL3/SDL.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <jni.h>
#include <future>
#include <unistd.h>
#include "keymap_sdl.h"

bool touch_action(int a);           // touch_android.cpp
bool touch_driving();
void touch_frame();

static SDL_Window *g_sdl_window;
static std::atomic<bool> g_vk_down[256];
static std::atomic<bool> g_surface_gone{false};
// The race paused as the app goes behind: Escape held for a moment, as a player would press it, and the app counted as in front while it
// is, so the pad's read takes it (window_pad: Esc in a race is the pause)
static std::atomic<unsigned long long> g_bg_esc_until{0};
static std::atomic<float> g_mouse_x{-1}, g_mouse_y{-1};
// a finger as the pointer (finger_event, below)
static std::atomic<bool> g_finger_mouse{false};     // the pointer is a finger now (not a mouse)
static std::atomic<bool> g_finger_left{false};      // the finger's click, held a moment
static std::atomic<bool> g_finger_scrolling{false}; // a drag or its glide: the pointer points at nothing meanwhile

short GetAsyncKeyState(int vk)
{
    if (vk == VK_ESCAPE && GetTickCount64() < g_bg_esc_until) return (short)0x8000;
    if (vk == VK_SHIFT) return (g_vk_down[VK_LSHIFT] || g_vk_down[VK_RSHIFT]) ? (short)0x8000 : 0;
    if (vk == VK_CONTROL) return (g_vk_down[VK_LCONTROL] || g_vk_down[VK_RCONTROL]) ? (short)0x8000 : 0;
    if (vk == VK_MENU) return (g_vk_down[VK_LMENU] || g_vk_down[VK_RMENU]) ? (short)0x8000 : 0;
    return vk > 0 && vk < 256 && g_vk_down[vk] ? (short)0x8000 : 0;
}

short GetKeyState(int vk)
{
    if (vk == VK_CAPITAL) return (short)(((SDL_GetModState() & SDL_KMOD_CAPS) ? 1 : 0) | (GetAsyncKeyState(vk) & 0x8000));
    return GetAsyncKeyState(vk);
}

// The window as the shared code knows it (window.cpp's g_hwnd: "is there a window, is it in front"): a token of its own, not the
// ANativeWindow, which is another one after every return from behind and none while the app is behind. The app counts as in front
// while it is, and for the moment of the pause's Esc as it goes behind (lifecycle, below).
static HWND window_token() { return (HWND)&g_sdl_window; }
static HWND GetForegroundWindow()
{
    return (g_active || GetTickCount64() < g_bg_esc_until) ? window_token() : nullptr;
}

// the pointer shown while the menus want it (window_cursor_frame); a finger is no pointer and shows none
static void PostMessageA(HWND, UINT m, int, int)
{
    if (m == WM_CURSORSTATE) g_cursor_on ? SDL_ShowCursor() : SDL_HideCursor();
}

bool window_surface_lost() { return g_surface_gone; }

void *window_handle()
{
    if (!g_sdl_window || g_surface_gone) return nullptr;
    return SDL_GetPointerProperty(SDL_GetWindowProperties(g_sdl_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
}

void window_screen_size(int &w, int &h)
{
    w = h = 0;
    if (g_sdl_window) SDL_GetWindowSizeInPixels(g_sdl_window, &w, &h);
    if (w <= 0 || h <= 0)
        if (const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay())) w = (int)(m->w * m->pixel_density), h = (int)(m->h * m->pixel_density);
    if (w < h) std::swap(w, h);         // landscape, whichever way the phone was held as it was asked
}
void window_view_size(int &w, int &h) { window_screen_size(w, h); }
int window_monitor_count() { return 1; }
void window_monitor_size(int index, int &w, int &h)
{
    if (index == 1) window_screen_size(w, h);
    else w = h = 0;
}
int window_monitor_number(int index) { return index == 1 ? 1 : 0; }
std::string window_monitor_name(int) { return ""; }
int window_monitor_now() { return 1; }
void window_set_monitor(int) {}
void window_set_fullscreen(bool) {}
void window_set_size(int, int) {}

// Frame Rate's list above 60: what the screen's modes have (an S20+: 120)
void window_screen_rates(std::vector<int> &rates)
{
    rates.clear();
    int n = 0;
    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &n);
    for (int i = 0; modes && i < n; i++) {
        const int r = (int)(modes[i]->refresh_rate + 0.5f);
        if (r > 60 && std::find(rates.begin(), rates.end(), r) == rates.end()) rates.push_back(r);
    }
    SDL_free(modes);
    if (const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay())) {
        const int r = (int)(m->refresh_rate + 0.5f);
        if (r > 60 && std::find(rates.begin(), rates.end(), r) == rates.end()) rates.push_back(r);
    }
    std::sort(rates.begin(), rates.end());
}

// The screen asked for the rate chosen (ANativeWindow_setFrameRate, Android 11 and later; Android 10 has no way to ask, and keeps its own)
static void ask_frame_rate()
{
    typedef int32_t (*SetFrameRate)(ANativeWindow *, float, int8_t);
    static const auto set = (SetFrameRate)dlsym(RTLD_DEFAULT, "ANativeWindow_setFrameRate");
    ANativeWindow *w = (ANativeWindow *)window_handle();
    if (!set || !w) return;
    const float rate = g_cfg.pictures > 60 && g_cfg.pictures < 1000 ? (float)g_cfg.pictures : 60.0f;
    const int32_t r = set(w, rate, 0 /* ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT */);
    fprintf(stderr, "window: the screen asked for %.0f Hz (%d)\n", rate, (int)r);
}
void window_rate_changed() { ask_frame_rate(); }
void window_rate_restore() {}

// Started again as another profile (Extras' Playable Traffic Cars, the profiles): the activity is told to start the game anew with the
// profile and no_intro in its intent; it sets them as HP2_PROFILE and HP2_NOINTRO before the library starts (HP2Activity.java)
void window_relaunch(const std::string &profile, bool no_intro)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject activity = (jobject)SDL_GetAndroidActivity();
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    jmethodID m = env->GetMethodID(cls, "relaunch", "(Ljava/lang/String;Z)V");
    if (m) {
        pc_save_on_exit();
        host_log_flush();
        jstring p = env->NewStringUTF(profile.c_str());
        env->CallVoidMethod(activity, m, p, (jboolean)no_intro);
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(p);
        native_vk_cache_exit();         // the shaders kept, as the game's end keeps them; RelaunchActivity ends this process
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

void pc_save_on_exit();

// the game ends: what WM_DESTROY does on Windows, then the process
static void window_end()
{
    window_rumble(0, 0);
    pad_settle(150);
    pc_save_on_exit();
    native_vk_cache_exit();
    host_log_flush();
    _exit(0);
}

void window_quit()
{
    SDL_Event e = {};
    e.type = SDL_EVENT_QUIT;
    if (g_sdl_window) SDL_PushEvent(&e);
    else _exit(0);
}

// A place of the window in the GS's 512 x 448 as the 2D is laid out (the 4:3 block, or the wide picture's); false outside it
static bool window_to_menus(float mx, float my, float &x, float &y)
{
    int ww, wh;
    SDL_GetWindowSize(g_sdl_window, &ww, &wh);
    if (ww <= 0 || wh <= 0 || mx < 0) return false;
    float f = native_frame_wide() ? native_narrow() : 1.0f;
    float aspect = (4.0f / 3.0f) / f;
    float bw = (float)ww, bh = (float)wh;
    if (bw > bh * aspect) bw = bh * aspect;
    else bh = bw / aspect;
    float bx = (ww - bw) / 2, by = (wh - bh) / 2;
    float fx = (mx - bx) / bw, fy = (my - by) / bh;
    x = 256 + (fx * 512 - 256) / f;
    y = fy * 444;
    return fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1;
}

// The menus' pointer, in the GS's 512 x 448 as the 2D is laid out: as window.cpp's, from SDL's mouse (a finger is the mouse in the menus)
bool window_mouse(float &x, float &y, bool &left)
{
    left = false;
    if (!g_sdl_window || !g_active) return false;
    float mx, my;
    left = (SDL_GetMouseState(&mx, &my) & SDL_BUTTON_LMASK) != 0;
    if (g_finger_mouse) {
        // a finger: its click as the tap gives it, at the tap's place; while it pulls a list it points at nothing
        if (g_finger_scrolling) return false;
        left = g_finger_left;
        mx = g_mouse_x, my = g_mouse_y;
    }
    if (g_mouse_x < 0) return false;
    return window_to_menus(mx, my, x, y);
}

// The lifecycle, on the thread that tells it (Android's UI thread), before the surface goes: the renderer must know at once
static bool SDLCALL lifecycle(void *, SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        // in a race and not paused: the pause, as Esc pressed (window_pad reads it within a frame or two)
        if (pc_car_input() && !pc_pause_menu()) g_bg_esc_until = GetTickCount64() + 400;
        g_surface_gone = true;
        g_active = false;
        pad_rumble_quiet(true);
        fprintf(stderr, "window: the app goes behind%s\n", g_bg_esc_until > GetTickCount64() ? ", the race paused" : "");
        break;
    case SDL_EVENT_DID_ENTER_BACKGROUND:
        pc_save_on_exit();          // Android may end a process behind others without a word: the profile as it is now (not in a race)
        host_log_flush();
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        g_surface_gone = false;
        g_active = true;
        pad_rumble_quiet(false);
        fprintf(stderr, "window: the app is in front again\n");
        break;
    case SDL_EVENT_TERMINATING:
        window_end();
        break;
    default:
        break;
    }
    return true;
}

// A key of the PC's held by a touch button (TouchControls: F8 for the Cheat Menu, Backspace for the debug cameras)
void window_android_key(int vk, bool down)
{
    if (vk > 0 && vk < 256) g_vk_down[vk] = down;
}

// A finger as the menus' pointer (SDL's touch mouse, SDL_HINT_TOUCH_MOUSE_EVENTS): a tap is a click where it lands; a drag up or
// down is a list pulled by the finger, a row for every row's height it moves, and let go moving it goes on by itself, slower and
// slower, and stops on a row (the user, 2026-12-16: kinetic scrolling in the menus). The rows go by the menus' own scroll, the
// mouse wheel's (pcmenu.cpp: the selection moved, the list with it). A click is only given as the finger lifts without having
// dragged, held for a few frames so that the menu's read of the button sees it.
struct Finger {
    bool down = false, dragging = false;
    bool swiped = false;        // this touch was a swipe across (or the car select's up or down): no list, no tap
    float start_x = 0, start_y = 0, last_x = 0, last_y = 0, acc = 0;
    float vx = 0, vy = 0;       // the orbit's: the finger's speed both ways, pixels a second
    unsigned long long move_t = 0;
    unsigned long long last_t = 0;
    float v = 0;                // the finger's speed, pixels a second (smoothed)
    bool fling = false;         // let go moving: the list goes on
    unsigned long long fling_t = 0;
    unsigned long long tap_up_at = 0;
    bool caught = false;        // this touch landed on a list gliding: it stops the glide and is no tap (as a phone's list)
};
static Finger g_finger;
static std::mutex g_finger_lock;
static float finger_row()
{
    int w = 0, h = 0;
    if (g_sdl_window) SDL_GetWindowSize(g_sdl_window, &w, &h);
    return h > 0 ? h * 28.0f / 448.0f : 40.0f;      // a menu row's height: 28 of the 448 lines the menus are laid out in
}

static void finger_rows(float &acc)
{
    const float row = finger_row();
    // (one notch at a time against window_wheel's taking them on the game's thread)
    const auto notch = [](int d) {
        int w = g_wheel.load();
        while (w + d <= 4 && w + d >= -4 && !g_wheel.compare_exchange_weak(w, w + d)) {}
        g_wheel_at = GetTickCount64();
    };
    while (acc >= row) acc -= row, notch(1);        // pulled down: the rows above
    while (acc <= -row) acc += row, notch(-1);
}

// A long list of the menus (pcmenu.cpp, list_frame) follows the finger as a phone's list does (the user, 2026-12-16: "scroll as
// menus scroll on phones"): while it says so, the drag and its glide are kept as a distance, a fraction of the window's height,
// taken by the menus each frame; elsewhere they are the wheel's notches as before (the game's short menus move their highlight).
static std::atomic<bool> g_finger_smooth{false};
static float g_finger_dy;       // under g_finger_lock

void window_finger_smooth(bool on) { g_finger_smooth = on; }

bool window_finger_take(float &dy, bool &active)
{
    std::lock_guard<std::mutex> hold(g_finger_lock);
    dy = g_finger_dy;
    g_finger_dy = 0;
    active = g_finger.down || g_finger.fling;
    return dy != 0 || active;
}

// Swipes and the car select (the user, 2026-12-16: "swipe sideways for the cars, up and down for the colour, the finger turns the
// camera in the car's view; left and right in the race menu's options"). pcmenu.cpp says each frame what the screen wants
// (window_finger_gesture): 0 the menus (a drag up or down is the list, a swipe across is Left / Right), 1 the car select (a swipe
// either way is that way's press, no list), 2 the car select's view of the car (the finger held moving holds that way's direction).
// A swipe goes the way a phone's do: the things under the finger move with it, so a swipe to the left is Right (the next car, the next
// value) and one up is Down. The game's thread takes a swipe (window_finger_swipe) and the held directions (window_finger_hold).
static std::atomic<int> g_finger_gesture{0};
static std::atomic<int> g_finger_swipe{-1};     // a swipe's button (PCB_*), not yet taken
static std::atomic<int> g_finger_hold{0};       // the orbit's held directions (1 << PCB_*)
// where the last swipe began (window's points): the two players' car select gives a swipe on the lower half to player 2
static std::atomic<float> g_swipe_x{-1}, g_swipe_y{-1};
// a finger down that has not moved yet (no drag, no swipe): where it is, window's points, -1 none. The menus' arrows repeat while one
// is held on them, as the game's own repeat of a held button (pcmenu.cpp, mouse_frame; the user, 2026-12-16: "the arrows on the
// selectors do not work from a finger")
static std::atomic<float> g_still_x{-1}, g_still_y{-1};

void window_finger_gesture(int mode) { g_finger_gesture = mode; }
int window_finger_swipe() { return g_finger_swipe.exchange(-1); }
int window_finger_hold() { return g_finger_hold.load(); }
bool window_finger_swipe_from(float &x, float &y)
{
    return g_sdl_window && g_swipe_x >= 0 && window_to_menus(g_swipe_x, g_swipe_y, x, y);
}
bool window_finger_held(float &x, float &y)
{
    return g_sdl_window && g_finger_mouse && g_still_x >= 0 && window_to_menus(g_still_x, g_still_y, x, y);
}

// the orbit: a direction held while the finger goes that way faster than a few rows a second
static void finger_orbit(const Finger &f)
{
    const float least = finger_row() * 1.5f;
    int m = 0;
    if (f.down && f.dragging) {
        if (f.vx > least) m |= 1 << PCB_LEFT;           // the finger to the right: the car turns with it
        if (f.vx < -least) m |= 1 << PCB_RIGHT;
        if (f.vy > least) m |= 1 << PCB_UP;
        if (f.vy < -least) m |= 1 << PCB_DOWN;
    }
    g_finger_hold = m;
}

static void finger_move(float &acc, float d)
{
    int w = 0, h = 0;
    if (g_sdl_window) SDL_GetWindowSize(g_sdl_window, &w, &h);
    if (g_finger_smooth && h > 0) {
        g_finger_dy += d / (float)h;
        acc = 0;
        return;
    }
    acc += d;
    finger_rows(acc);
}

static void finger_event(const SDL_Event &e)
{
    std::lock_guard<std::mutex> hold(g_finger_lock);
    Finger &f = g_finger;
    const unsigned long long now = GetTickCount64();
    g_finger_mouse = true;
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
        f.caught = f.fling;
        f.down = true, f.dragging = false, f.fling = false, f.swiped = false;
        if (!f.caught) g_still_x = e.button.x, g_still_y = e.button.y;
        f.start_x = f.last_x = e.button.x, f.start_y = f.last_y = e.button.y, f.acc = 0, f.v = 0, f.vx = f.vy = 0, f.last_t = f.move_t = now;
        g_finger_hold = 0;
        g_finger_scrolling = false;
        // (the pointer does not go there yet: a finger that then drags is a list pulled, not a row chosen; a tap puts it there as it lifts)
        g_input_kind = 0;
    } else if (e.type == SDL_EVENT_MOUSE_MOTION) {
        if (!f.down) return;
        const int mode = g_finger_gesture;
        const float sx = e.motion.x - f.start_x, sy = e.motion.y - f.start_y, row = finger_row();
        if (mode == 2) {                    // the car's view: the finger turns the camera while it moves
            const float mdt = (now - f.move_t) / 1000.0f;
            if (mdt > 0) {
                f.vx = f.vx * 0.5f + 0.5f * ((e.motion.x - f.last_x) / mdt);
                f.vy = f.vy * 0.5f + 0.5f * ((e.motion.y - f.last_y) / mdt);
                f.move_t = now;
            }
            if (!f.dragging && (fabsf(sx) > row * 0.3f || fabsf(sy) > row * 0.3f)) f.dragging = true, g_finger_scrolling = true, g_still_x = -1;
            f.last_x = e.motion.x, f.last_y = e.motion.y, f.last_t = now;
            finger_orbit(f);
            return;
        }
        if (f.swiped) return;               // (one swipe a touch)
        // a swipe across, before the list took the drag: the finger went sideways more than half a row, and more across than along
        // (the car select: either way, its up and down too)
        if (!f.dragging) {
            const bool across = fabsf(sx) > row * 0.6f && fabsf(sx) > 1.5f * fabsf(sy);
            const bool along = mode == 1 && fabsf(sy) > row * 0.6f && fabsf(sy) > 1.5f * fabsf(sx);
            if (across || along) {
                f.swiped = true, f.dragging = true;
                g_finger_scrolling = true;
                g_still_x = -1;
                g_swipe_x = f.start_x, g_swipe_y = f.start_y;
                g_finger_swipe = across ? (sx < 0 ? PCB_RIGHT : PCB_LEFT) : (sy < 0 ? PCB_DOWN : PCB_UP);
                return;
            }
            if (mode == 1) return;          // (the car select has no list to pull)
        }
        const float dy = e.motion.y - f.last_y;
        // a smooth list starts following sooner: a phone's lists move with the finger at once, a short menu's notches wait a row
        if (!f.dragging && fabsf(sy) > row * (g_finger_smooth ? 0.25f : 0.4f) && fabsf(sy) >= fabsf(sx)) {
            f.dragging = true;
            g_finger_scrolling = true;
            g_still_x = -1;
            f.acc = 0;
            finger_move(f.acc, e.motion.y - f.start_y);
        } else if (f.dragging) {
            finger_move(f.acc, dy);
        }
        const float dt = (now - f.last_t) / 1000.0f;
        if (dt > 0) f.v = f.v * 0.6f + 0.4f * (dy / dt);
        f.last_y = e.motion.y, f.last_t = now;
    } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT) {
        if (!f.down) return;
        f.down = false;
        g_finger_hold = 0;
        g_still_x = -1;
        if (f.caught && !f.dragging) {      // (it stopped a glide: no tap)
            g_finger_scrolling = false;
            return;
        }
        if (f.swiped || g_finger_gesture == 2) {
            g_finger_scrolling = false;
            if (!f.dragging) {              // (a tap in the car's view: a click as anywhere)
                g_mouse_x = e.button.x, g_mouse_y = e.button.y;
                g_mouse_moved = true;
                mouse_used();
                g_finger_left = true;
                f.tap_up_at = now + 80;
            }
            return;
        }
        if (!f.dragging) {
            g_mouse_x = e.button.x, g_mouse_y = e.button.y;
            g_mouse_moved = true;
            mouse_used();
            g_finger_left = true;
            f.tap_up_at = now + 80;
        } else if (now - f.last_t < 100 && fabsf(f.v) > finger_row() * 3) {
            f.fling = true, f.fling_t = now;
        } else {
            g_finger_scrolling = false;
        }
    }
}

// on the events' thread, every few milliseconds: the click let go, the list's glide
static void finger_tick()
{
    std::lock_guard<std::mutex> hold(g_finger_lock);
    Finger &f = g_finger;
    const unsigned long long now = GetTickCount64();
    if (f.tap_up_at && now >= f.tap_up_at) f.tap_up_at = 0, g_finger_left = false;
    if (g_finger_gesture == 2 && f.down && now - f.move_t > 60) {      // the finger held still: the camera stops
        f.vx *= 0.5f, f.vy *= 0.5f, f.move_t = now;
        finger_orbit(f);
    }
    if (!f.fling) return;
    const float dt = (now - f.fling_t) / 1000.0f;
    if (dt <= 0) return;
    f.fling_t = now;
    finger_move(f.acc, f.v * dt);
    f.v *= expf(-(g_finger_smooth ? 2.5f : 4.0f) * dt);     // slower and slower (a phone's list glides longer)
    // too slow to go on: it stops. A smooth list ends its glide at three rows a second and snaps onto the nearest row (pcmenu.cpp,
    // list_frame's settle; the user, 2026-12-16: "it does not settle on an item after the scroll" - at half a row a second it crept on)
    if (fabsf(f.v) < finger_row() * (g_finger_smooth ? 3.0f : 2.0f)) {
        f.fling = false, f.acc = 0;
        g_finger_scrolling = false;
    }
}

bool window_finger() { return g_finger_mouse; }

static void on_event(const SDL_Event &e)
{
    if ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) && e.button.which == SDL_TOUCH_MOUSEID) {
        finger_event(e);
        return;
    }
    if (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which == SDL_TOUCH_MOUSEID) {
        finger_event(e);
        return;
    }
    if ((e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_WHEEL)) g_finger_mouse = false;
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN: {
        const int vk = sdl_scancode_to_vk(e.key.scancode);
        if (!vk) break;
        g_vk_down[vk] = true;
        // a real keyboard types; the phone's Back (Escape too) is no keyboard: the finger stays the pointer, the hints stay
        if (!e.key.repeat && vk != VK_LWIN && vk != VK_RWIN && e.key.scancode != SDL_SCANCODE_AC_BACK)
            g_input_kind = 0, g_mouse_at = 0, g_finger_mouse = false;
        const bool shift = (e.key.mod & SDL_KMOD_SHIFT) != 0;
        if (g_text_on)
            if (const int ch = text_char(vk, shift))
                if ((ch != 13 || g_text_enter_free) && (ch != 27 || g_text_esc_free)) text_push(ch);
        if (!g_text_on && g_text_armed && !e.key.repeat)
            if (const int ch = text_char(vk, shift))
                if (ch >= 32 && ch < 127) text_push(ch);
        break;
    }
    case SDL_EVENT_KEY_UP: {
        const int vk = sdl_scancode_to_vk(e.key.scancode);
        if (!vk) break;
        g_vk_down[vk] = false;
        if (vk == VK_RETURN) g_text_enter_free = true;
        if (vk == VK_ESCAPE) g_text_esc_free = true;
        break;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        static float from_x = -1, from_y = -1;
        g_mouse_x = e.motion.x, g_mouse_y = e.motion.y;
        mouse_used();
        if (from_x < 0) from_x = e.motion.x, from_y = e.motion.y;
        if (fabsf(e.motion.x - from_x) + fabsf(e.motion.y - from_y) >= 6) g_mouse_moved = true, from_x = e.motion.x, from_y = e.motion.y;
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        g_input_kind = 0;
        mouse_used();
        if (e.wheel.y != 0) {
            g_wheel += e.wheel.y > 0 ? 1 : -1;
            g_wheel_at = GetTickCount64();
            if (g_wheel > 4) g_wheel = 4;
            if (g_wheel < -4) g_wheel = -4;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        g_mouse_x = e.button.x, g_mouse_y = e.button.y;
        g_input_kind = 0;
        mouse_used();
        if (e.button.button == SDL_BUTTON_LEFT) g_vk_down[VK_LBUTTON] = true;
        if (e.button.button == SDL_BUTTON_RIGHT) g_vk_down[VK_RBUTTON] = true;
        if (e.button.button == SDL_BUTTON_MIDDLE) g_vk_down[VK_MBUTTON] = true;
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.button == SDL_BUTTON_LEFT) g_vk_down[VK_LBUTTON] = false;
        if (e.button.button == SDL_BUTTON_RIGHT) g_vk_down[VK_RBUTTON] = false;
        if (e.button.button == SDL_BUTTON_MIDDLE) g_vk_down[VK_MBUTTON] = false;
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        for (auto &k : g_vk_down) k = false;        // a key held as the app lost the keyboard is never told let go
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        ask_frame_rate();
        break;
    case SDL_EVENT_QUIT:
        window_end();
        break;
    default:
        break;
    }
}

int window_dpi_aware() { return 2; }
void window_dpi_thread() {}

// The window and its events on a thread of their own, as on Windows. SDL's "main thread" is the one that starts its video (SDL_IsMainThread:
// SDL_VideoThreadID), and its events must be pumped there (SDL_PumpEventsInternal asserts it in a debug build): so the video starts on
// the events' thread too, and the game waits for the window.
void window_start()
{
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");        // Back is the game's (Escape), not the activity's end
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");              // a finger is the mouse (the menus' pointer)
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "1");          // the events wait while the app is behind; the game does not
    std::promise<bool> made;
    std::future<bool> ready = made.get_future();
    std::thread([&made] {
        phase_thread("window");
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
            host_fatal(std::string("The window could not start: ") + SDL_GetError());
            made.set_value(false);
            return;
        }
        SDL_AddEventWatch(lifecycle, nullptr);
        g_sdl_window = SDL_CreateWindow("Need for Speed: Hot Pursuit 2", 0, 0, SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!g_sdl_window) {
            host_fatal(std::string("The window could not be made: ") + SDL_GetError());
            made.set_value(false);
            return;
        }
        SDL_HideCursor();
        g_hwnd = window_token();
        made.set_value(true);
        SDL_Event e;
        for (;;) {
            if (SDL_WaitEventTimeout(&e, 4)) on_event(e);
            finger_tick();
        }
    }).detach();
    if (!ready.get()) return;
    if (getenv("HP2_CURSORSTART")) g_cursor_on = true, mouse_used();
    int w, h;
    window_screen_size(w, h);
    fprintf(stderr, "window: %d x %d pixels\n", w, h);
    ask_frame_rate();
}
