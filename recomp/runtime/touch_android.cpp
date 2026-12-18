// Android's touch controls, the game's side (work/android, part 3). The buttons themselves are Java, over the game
// (dev.nfshp2.port.TouchControls): a finger on one of them holds one of the keyboard's driving actions (pcconfig.h, PcAction and the
// PCB_ buttons it shares), read with the keyboard's own (window.cpp, player 1's actions) and so sent to the game by pcactions.cpp as
// the keyboard's are: the game's events, their values, the first scan. The touch controls are player 1's alone.
//
// Which buttons are up is the game's to say (the user, 2026-12-16: "every race its own logic"), once a frame and to the overlay only
// when it changes: a race to drive in or not (no buttons in the menus: a finger is the pointer there), a cop or a racer, the
// gearbox, and the Extras that add a button (Speed Boost for All Cars, Slow Motion, Cheat Menu) and the touch page's debug cameras.
#include "win_compat.h"
#include "pcconfig.h"
#include "pcmenu.h"

#include <SDL3/SDL.h>
#include <jni.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>

bool pc_manual_gears(int port);         // pcactions.cpp
void window_android_key(int vk, bool down);     // window_android.inc
#ifdef HP2_DEBUGCAM
bool pc_debugcam_on();                  // debugcam.cpp
#endif

namespace {
std::atomic<bool> g_touch[PCA_COUNT];
std::atomic<bool> g_touch_driving{false};       // the touch controls had a finger on them since the last gamepad or key press

// what the overlay was last told
int g_told_state = -1, g_told_settings = -1;

void call_activity(const char *name, const char *sig, int a, int b)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject activity = (jobject)SDL_GetAndroidActivity();
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID m = env->GetMethodID(cls, name, sig)) {
        if (sig[1] == ')') env->CallVoidMethod(activity, m);
        else env->CallVoidMethod(activity, m, (jint)a, (jint)b);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}
}   // namespace

// a touch button held: player 1's driving action a (PCB_* or PCA_*)
bool touch_action(int a) { return a >= 0 && a < PCA_COUNT && g_touch[a].load(std::memory_order_relaxed); }

// the touch controls drive now (the phone's vibration motor plays the car's shakes then: window_android.inc)
bool touch_driving() { return g_touch_driving.load(std::memory_order_relaxed); }

// The state the buttons go by (bits): 1 a race to drive in, 2 a cop, 4 a manual gearbox, 8 Speed Boost for All Cars, 16 Slow
// Motion, 32 the Cheat Menu's button (in the menus before a race, where its F8 works), 64 the debug cameras' button (a race of one
// player), 128 a debug camera is on. Settings: size | opacity << 8 | mirror << 16 | notch << 17.
void touch_frame()
{
    const bool racing = pc_racing();
    int state = 0;
    if (pc_car_input_port(0) && pc_actions_port(0)) state |= 1;
    if (pc_cop_mode()) state |= 2;
    if (pc_manual_gears(0)) state |= 4;
    if (g_cfg.boost_all) state |= 8;
    if (g_cfg.slow_motion && !pc_two_player_race()) state |= 16;
    if (g_cfg.cheat_menu && !racing) state |= 32;
#ifdef HP2_DEBUGCAM
    if (g_cfg.touch_debugcam && racing && !pc_two_player_race()) state |= 64;
    if (pc_debugcam_on()) state |= 128;
#endif
    if (!(state & 1))       // nothing held is left behind when the buttons go
        for (auto &t : g_touch) t.store(false, std::memory_order_relaxed);
    const int settings = g_cfg.touch_size | g_cfg.touch_opacity << 8 | (g_cfg.touch_mirror ? 1 << 16 : 0) | (g_cfg.touch_notch ? 1 << 17 : 0);
    if (state == g_told_state && settings == g_told_settings) return;
    if (state != g_told_state) fprintf(stderr, "touch: state %#x\n", state);
    g_told_state = state, g_told_settings = settings;
    call_activity("onGameState", "(II)V", state, settings);
}

// The game's shakes on the phone's own motor while the touch controls drive (the user's design, 2026-12-16): the same envelopes the
// gamepad's motors get (window_rumble_port, window_rumble_own: player 1's), as one strength, 0..255 (the small motor, on or off, as
// 160). Told to the activity when it changes by a step or, while on, every 50 ms (it plays each as a short pulse; HP2Activity.vibrate).
void touch_rumble(int small, int large)
{
    static int told = 0;
    static unsigned long long told_at = 0;
    int amp = large > 255 ? 255 : large < 0 ? 0 : large;
    if (small && amp < 160) amp = 160;
    if (!g_cfg.touch_vibration || !touch_driving() || !pc_racing()) amp = 0;
    const unsigned long long now = GetTickCount64();
    if (amp == told && (amp == 0 || now - told_at < 50)) return;
    if (amp && told && abs(amp - told) < 16 && now - told_at < 50) return;
    told = amp, told_at = now;
    call_activity("vibrate", "(II)V", amp, 0);
}

// Options > Controls > Touch (pcsettings.cpp): the overlay's editor over the game, and its layout back to the default
void touch_edit_layout() { call_activity("openTouchEditor", "()V", 0, 0); }
void touch_reset_layout() { call_activity("resetTouchLayout", "()V", 0, 0); }

extern "C" {

JNIEXPORT void JNICALL Java_dev_nfshp2_port_TouchControls_nativeAction(JNIEnv *, jclass, jint action, jboolean down)
{
    if (action >= 0 && action < PCA_COUNT) g_touch[action].store(down != 0, std::memory_order_relaxed);
    if (down) g_touch_driving = true;
}

// a key of the PC's (F8 for the Cheat Menu, Backspace for the debug cameras), held while the finger is
JNIEXPORT void JNICALL Java_dev_nfshp2_port_TouchControls_nativeKey(JNIEnv *, jclass, jint vk, jboolean down)
{
    window_android_key((int)vk, down != 0);
}

// a gamepad's or a key's press: the touch controls no longer drive
JNIEXPORT void JNICALL Java_dev_nfshp2_port_TouchControls_nativeOtherInput(JNIEnv *, jclass) { g_touch_driving = false; }

}   // extern "C"
