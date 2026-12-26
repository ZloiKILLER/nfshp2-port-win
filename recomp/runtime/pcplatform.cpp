// What the player sees of the PS2, as a PC game has it (recomp/docs/frontend-menus.md):
//  - the strings: FE_ENGLISH's table is patched as it loads, so every reader gets the new text;
//  - the button icons: BUTTONSOUT's sheet is repainted with the keys or gamepad buttons bound,
//    in the game's own FONT_A, whenever the bindings or the device in use change.
#include "win_compat.h"
#include "pclang.h"
#include "pcmenu.h"
#include "lan.h"
#include "hw.h"
#include "pad.h"
#include "pcconfig.h"
#include "pcheap.h"
#include "phase.h"
#include "host.h"
#include "png_read.h"
#include "port_fonts.h"
#include "policelog.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

// ---- strings -----------------------------------------------------------------------------
// The high bytes are the game's help characters: 0x80 START, 0x81 SELECT, 0x82..0x85 the D-pad,
// 0x86 Cross, 0x87 Triangle, 0x88 Square, 0x89 Circle, 0x8a L1, 0x8b R1. They draw as the icons below.
static const struct { int id; const char *text; } kText[] = {
    {10000, "PRESS ENTER"},
    {100004, "HUD"},
    {100021, "Keyboard and gamepad."},
    {100022, "Window, resolution, detail."},
    {100023, "Set what you want to see."},
    {100024, "Choose, add or delete a profile."},
    {100025, "Set your player names."},
    {100026, "See who made this game."},
    {150004, "Saved Game"},
    {151001, "Loading game settings."},
    {151003, "No saved game settings found."},
    {151004, "Saving game settings.@Do not close the game."},
    {151006, "The save folder cannot be opened.@ @Would you like to retry?"},
    {151007, "The save folder is damaged. Would you like to create it again?"},
    {151008, "Creating the save folder..."},
    {151009, "The save folder was created."},
    {151010, "The save folder cannot be created.@ @Do you want to try again?"},
    {151011, "There is not enough disk space to save the game. Do you want to try again?"},
    {151012, "The game could not be saved.@Do you want to try again?"},
    {151013, "Looking for saved games..."},
    {151014, "A new save folder was created."},
    {151015, "The save folder cannot be opened.@ Would you like to retry loading?"},
    {151016, "The save folder cannot be used."},
    {151017, "The save folder cannot be opened."},
    {151018, "The saved game could not be loaded.@Would you like to try again?"},
    {151020, "Overwrite the@saved game?"},
    {151022, "Current settings will be overwritten by the saved game. Continue?"},
    {151023, "Create a saved game?"},
    {151024, "The saved game could not be loaded."},
    {151025, "The save folder cannot be opened."},
    {151027, "The save folder cannot be opened. Do you want to try again?"},
    {151101, "The save folder is damaged."},
    {152001, "Creating the save folder..."},
    {200150, "\x87 Previous"},          // the race's results screens' hints, with a capital as the others (the user, 2026-12-01)
    {200151, "\x86 Next"},
    {300350, "Press \x81" " to reset your car."},
    {800023, "\x82 \x83 Tilt car"},
    {800024, "\x84 \x85 Rotate car"},
    {800026, "\x8b \x8d Zoom camera"},
    {800070, "\x82 \x83 Select save option"},
    {800071, "\x86 \x80 Use save option"},
    {802004, "\x82 \x83 Tilt car"},
    {802005, "\x84 \x85 Rotate car"},
    {802006, "\x82 \x83 \x84 \x85 Rotate and tilt car"},
    {802007, "\x8b \x8d Zoom camera"},
    {802010, "\x82 \x83 Tilt car"},
    {802011, "\x84 \x85 Rotate car"},
    {802012, "\x82 \x83 \x84 \x85 Rotate and tilt car"},
    {802013, "\x8b \x8d Zoom camera"},
    {900005, "Please connect@a gamepad for@player %d."},
    {900011, "Please connect a gamepad."},
    {940001, "Press \x80" " to enter this event."},
};

static u32 g_press_text;                    // the title's line, "PRESS ENTER" or "PRESS START"

// the LanguageDescription (payload of the chunk): NumHash +76, NumID +80, pHash +88, pID +92,
// pText +96. A table entry is {key, offset into pText}; the English hash table lists the same
// offsets, so a replaced string's entries there follow it.
static void patch_language(u32 desc)
{
    // Cross and START do the same in the menus and Enter is both: "Cross START Enter game mode"
    // says it once. In place, in the pool: the string only gets shorter
    u32 size = LW(desc + 84), text = LW(desc + 96);
    u8 *pool_text = host(text);
    for (u32 i = 0; i + 3 < size; i++)
        if (pool_text[i] == 0x86 && pool_text[i + 1] == ' ' && pool_text[i + 2] == 0x80) {
            u32 end = i + 3;
            while (end < size && pool_text[end]) end++;
            memmove(pool_text + i + 1, pool_text + i + 3, end - (i + 3));
            memset(pool_text + end - 2, 0, 2);
        }
    // The port's texts: in English the code's (kText), then for any language its file's #id lines (pclang.h). The title's line (10000)
    // gets room of its own: the device in use rewrites it (pc_paint_buttons).
    const int slot = (int)LW(desc + 72);
    std::vector<std::pair<int, std::string>> texts;
    if (slot == 0)
        for (auto &t : kText) texts.push_back({t.id, t.text});
    for (auto &o : pc_language_overrides(slot)) {
        bool had = false;
        for (auto &t : texts)
            if (t.first == o.first) t.second = o.second, had = true;
        if (!had) texts.push_back(o);
    }
    bool press = false;
    for (auto &t : texts) press |= t.first == 10000;
    if (!press) texts.push_back({10000, tr("PRESS ENTER")});
    u32 size_all = 0;
    for (auto &t : texts) size_all += t.first == 10000 ? 64 : (u32)t.second.size() + 1;
    u32 p = pc_alloc(size_all);             // a language's own: a change of language makes another (a few kilobytes)
    u32 nhash = LW(desc + 76), nid = LW(desc + 80), phash = LW(desc + 88), pid = LW(desc + 92), ptext = LW(desc + 96);
    for (auto &t : texts) {
        const u32 room = t.first == 10000 ? 64 : (u32)t.second.size() + 1;
        memcpy(host(p), t.second.c_str(), std::min<size_t>(t.second.size() + 1, room - 1));
        if (t.first == 10000) g_press_text = p;
        for (u32 i = 0; i < nid; i++) {
            if ((s32)LW(pid + i * 8) != t.first) continue;
            u32 was = LW(pid + i * 8 + 4), now = p - ptext;
            SW(pid + i * 8 + 4, now);
            for (u32 k = 0; k < nhash; k++)
                if (LW(phash + k * 8 + 4) == was) SW(phash + k * 8 + 4, now);
            break;
        }
        p += room;
    }
}

void HOOK_Loader__15LanguageManagerP6bChunk(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    u32 chunk = c.r[5].w[0];
    orig(c);
    if (c.r[2].w[0] != 1) return;
    u32 ret = c.r[2].w[0];
    patch_language(chunk + 8);              // LanguageDescription +72: the e_Languages it is
    c.r[2].d[0] = ret;
}

// ---- the sheet ----------------------------------------------------------------------------
// The keyboard and the gamepad's layouts. A port's layout is the word at +0xc8 of its joystick state (0x2f9530, 0xcc a port; 0x155020
// reads it): the configuration's id, 0x1e for the DualShock 2's first (A), and the game looks every button up by it each time. The
// layouts are the gamepad's (eight of them with layouts_patch.h, some with the D-pad for other things than steering). The keyboard
// has nothing to do with them: its keys are the game's actions (pcactions.cpp), sent to the handlers by their events, whatever
// button a layout ties those handlers to. So the word is the gamepad's at all times: the port does not touch it for the keyboard.
// (Until 2026-12-12 a player driving on the keys had their port given layout A, the old way's need: there the keys pressed a PS2
// pad's buttons. Kept with the keys and the actions both on it did harm (the user, 2026-12-11): every change of the device and
// every way out of the pause changed the word, the race's handlers were tied again and the pad's scanners told the game their
// state at their first scan, "throttle 0" over the held Up key; and the frame a gamepad was picked up its buttons went by layout
// A, where RT is R2, Shift Up, which the automatic gearbox makes a zone camera, before the throttle of its own layout.)
// With hp2.ini [keyboard] actions=0, the old way, the keys are still layout A's buttons and the port is given layout A while
// they drive: the layout chosen for the gamepad is kept and put back as soon as the gamepad is used, or the race is left.
// What the hints ask of the layout for the keyboard is asked of layout A by itself (HOOK_GetJoystickButtonChar).
static const u32 kKeyboardLayout = 0x1e;
static u32 g_layout_chosen[2];
static bool g_layout_keys[2];
static bool g_port_keys[2];                 // the player of the port drives on the keyboard (pc_keyboard_layout's word)
// The game does not look the buttons up by that word each time: a handler is tied to its buttons when it is added
// (Joystick::ConnectEventNodeConfig, 0x153c50: FindScannerConfig by the event, the pad's type and this word), and tied again only when
// the pad's type changes. The race's handlers are added by Player::SetInputMode, which comes while the screen before it is still up
// and the word is the gamepad's; the keyboard's word came a pad read later and changed nothing, so the keys went by the gamepad's
// layout (the throttle's key braking) until the type happened to be read anew, seconds into the race. So when the word is changed
// here the port's handlers are tied again, by the game's own function, before the next events are made (HOOK_GenerateJoyEvents).
static bool g_layout_changed[2];
// A layout of the player's own made anew (pc_custom_changed, below) is not a change of the word: only the handlers of the events
// that layout answers itself (custom::mine, the race's) are tied again. Tying them all was a bug of the page of that layout
// (the user, 2026-11-25: "one press of Left or Right turns a selector several times"): a tie puts a handler back to "never
// read" (+24 = 0, +28 = 1), and the scanner of the menus' directions (0x154a90, events 3..6: a press, then repeats after 25
// and every 6 ticks) takes a button that is down then for a new press. So a change made by Left or Right tied the menus'
// handlers, the button still held was pressed again the next frame, that changed the row and tied them again, and so on
// until the button was let go.
static bool g_custom_rebuilt[2];
namespace custom { bool mine(u32 event); }

void pc_keyboard_layout(int port, bool keys)
{
    static const bool off = getenv("HP2_NOKEYLAYOUT") != nullptr;      // a test: the keys under the gamepad's layout, as they were
    static const char *force = getenv("HP2_PADLAYOUT");                // a test: the gamepad's layout, as if chosen (hex id)
    port &= 1;
    const u32 at = 0x2f9530 + (u32)port * 0xcc + 0xc8;
    g_port_keys[port] = keys;
    if (force && !g_layout_keys[port]) SW(at, (u32)strtoul(force, nullptr, 16));
    if (off) return;
    if (keys && !g_cfg.key_actions) {
        if (!g_layout_keys[port]) g_layout_chosen[port] = LW(at), g_layout_keys[port] = true;
        if (LW(at) != kKeyboardLayout) SW(at, kKeyboardLayout), g_layout_changed[port] = true;
    } else if (g_layout_keys[port]) {
        if (LW(at) != g_layout_chosen[port]) g_layout_changed[port] = true;
        SW(at, g_layout_chosen[port]);
        g_layout_keys[port] = false;
    }
}

// GetJoystickButtonChar (0x155270: the port, an event): the help character of the button the port's layout gives the event. The
// objective's lines fill a button in with it: a cop's "%c target/untarget speeders" is event 126, the horn / siren (PreRaceBlurb's
// HandleEvent 0x1e34a8, PauseRaceObjective's 0x171a28). The keyboard's keys are painted as layout A's buttons (draw_button: a
// button's key is the key of what that button does in A), so with the keyboard in use the character is asked of layout A, whatever
// the gamepad's layout is: a gamepad on layout I has the horn on R1, and the keyboard's icon was R1's key where the target is the
// horn's (the user, 2026-11-26). The word is put back at once. The keyboard is in use for the port: player 1's while the keyboard
// was the last device (window_input_kind), and the port's player driving on it (player 2 on a shared keyboard).
void HOOK_GetJoystickButtonChar(Ctx &c, void (*orig)(Ctx &))
{
    const u32 port = c.r[4].w[0] & 1;
    const u32 at = 0x2f9530 + port * 0xcc + 0xc8;
    const u32 was = LW(at);
    if ((window_input_kind() == 1 && !g_port_keys[port]) || was == kKeyboardLayout) {
        orig(c);
        return;
    }
    SW(at, kKeyboardLayout);
    orig(c);
    SW(at, was);
}

// ---- a DualSense's adaptive triggers ---------------------------------------------------------------------------------
// The user, 2026-11-25: "let us first try to make the triggers adaptive for the DualSense". The pedal's trigger resists the
// finger: the brake's harder than the throttle's. Which trigger is which pedal is the layout's to say, whichever layout the
// player has (the game's, the modern one, the player's own): the game's own table of buttons is asked, by its own function
// (FindScannerConfig, 0x155138: the event, the pad's type, the layout chosen), for the throttle's button (the events 114 its
// pressure and 113 the button) and the brake's (117, 116), and a button is a trigger by its picture in the entry (+24: 140
// L2, 141 R2, the left and the right trigger of a PC gamepad). A pedal on another button leaves the triggers loose, and so
// does everything that is not driving: the menus, the pause, a replay, a wheel on the port (its type is not a gamepad's).
// The setting, the gamepad's kind and whose it is are window.cpp's (window_triggers); the packet is pad.cpp's.
// What the triggers go by besides the layout (the user, 2026-11-25: the kerbs, a blown tyre, the brake by the speed; and "the
// triggers are heavy all the time now, let us make them lighter"). The car's own numbers, read where the game reads them
// for the gamepad's motors: Car::MaybeRumble (0x134378), once a world step for each car a player drives, never in a replay
// or a demo. The car's player is at +24 and the player's port at +8; the function goes no further with no player, or with
// a driver (+28) whose word at +18 is set, and neither is taken here. Of the car:
//  - the speed, +964 (what the game compares with 5 and 13 for a kerb's one bump or two);
//  - the ground under each wheel, four words from +868: 30 and 31 are the kinds the game gives its road bumps for, the
//    kerbs and the rumble strips;
//  - blown tyres, the byte at +2125 (more than 0), and when, +2128, by the world's timer (0x330c78, 1/4000 s): the game's own
//    shake of them fades in 7 s (0.00025 * 1/7 a tick).
struct TriggerCar {
    unsigned long long seen = 0;    // the frame it was read in (g_trigger_frame)
    float speed = 0, blown_fresh = 0;       // (1 as the tyre goes, 0 from 7 s after)
    float rpm = 0, redline = 0, rpm_top = 0;        // the engine's speed, its red line and its top (0: not known)
    int gear = -1;                          // the gear the car is in (-1: not known)
    bool kerb = false, blown = false;
};
static TriggerCar g_trigger_car[2];
static unsigned long long g_trigger_frame = 8;

void HOOK_MaybeRumble__3Car(Ctx &c, void (*orig)(Ctx &))
{
    const u32 car = c.r[4].w[0], player = LW(car + 24), driver = LW(car + 28);
    if (player && !(driver && (LH(driver + 18) & 0xffff))) {
        const u32 port = LW(player + 8);
        if (port < 2) {
            TriggerCar &t = g_trigger_car[port];
            const auto real = [](u32 at) {
                const u32 w = LW(at);
                float f;
                memcpy(&f, &w, sizeof f);
                return f;
            };
            t.seen = g_trigger_frame;
            t.speed = fabsf(real(car + 964));
            t.kerb = false;
            for (u32 wheel = 0; wheel < 4; wheel++) t.kerb = t.kerb || LW(car + 868 + wheel * 4) - 30 < 2;
            t.blown = (s8)LB(car + 2125) > 0;
            const u32 since = LW(car + 2128);
            const float fresh = since && since != 0x7fffffff ? 1.0f - (float)(s32)(LW(c.r[28].w[0] - 19576) - since) * 0.00025f / 7.0f : 0.0f;
            t.blown_fresh = fresh < 0 ? 0 : fresh > 1 ? 1 : fresh;
            // The engine's speed as the car's sound has it, +980 (PlayerEngineSound::UpdateToRedLineRPM, 0x210880, writes it
            // there each frame), and the red line the same function reads for a car of kind 1 (+36): +48, its +68 the
            // DriveTrain, its +20 the Engine, its +16 the EngineInfo {idle, red line, top}.
            // The gear: the DriveTrain's +48 (GetCurrentGear, 0x18c128; +44 is the gear wanted, +52 the one before, +56 the
            // clutch). The same function counts 0 and 1 as no gear to rev out (reverse and neutral), 2 the first.
            t.rpm = real(car + 980);
            t.redline = t.rpm_top = 0;
            t.gear = -1;
            if (LW(car + 36) == 1)
                if (const u32 body = LW(car + 48))
                    if (const u32 train = LW(body + 68)) {
                        t.gear = (int)LW(train + 48);
                        if (const u32 engine = LW(train + 20))
                            if (const u32 info = LW(engine + 16)) t.redline = real(info + 4), t.rpm_top = real(info + 8);
                    }
        }
    }
    void steps60_rumble(Ctx &c, void (*orig)(Ctx &));       // recomp/renderer/game/steps60.cpp: the bumps of a whole step of the PS2's
    steps60_rumble(c, orig);
}

// The effects, by the car (nothing of this was felt by me; the numbers are the user's to set by his hand):
//  - ordinary driving: the triggers are loose, both of them;
//  - a blown tyre: both pedals' triggers resist, the brake's harder, for as long as the tyre is blown;
//  - a gear change: a short kick in both pedals' triggers (below);
// That is all there is now. The car's speed, its engine's speed and the kerbs under its wheels are still read above and not
// used: builds of the same day had the brake by the speed, a shake of the throttle at high revs and a drumming on kerbs, and
// the user took each of them out.
static void adaptive_triggers(Ctx &c)
{
    static const bool off = getenv("HP2_NOTRIGGERS") != nullptr;
    unsigned want[2][2] = {};
    g_pc_ctx = &c;
    for (int port = 0; port < 2 && !off; port++) {
        if (!g_cfg.pad_adaptive[port] || !window_pad_dualsense(port)) continue;
        if (!pc_car_input_port(port) || pc_replay_playing()) continue;
        if (g_port_keys[port]) continue;            // driving on the keys: the pad on the desk is loose (its layout is its own now)
        if (LB(0x330350 + (u32)port) != 0x79) continue;                 // CurrentJoystickTypes: a DualShock 2 in analog mode
        const u32 layout = LW(0x2f9530 + (u32)port * 0xcc + 0xc8);
        const auto trigger_of = [layout](u32 pressure, u32 button) {    // 0 the left trigger, 1 the right, -1 neither
            for (u32 event : {pressure, button})
                if (const u32 entry = pc_call(0x155138, event, 0x79, layout)) {
                    const u32 picture = LW(entry + 24);
                    if (picture == 140 || picture == 141) return (int)(picture - 140);
                }
            return -1;
        };
        const int throttle = trigger_of(114, 113), brake = trigger_of(117, 116);
        static int told[2] = {-2, -2};
        if (told[port] != throttle * 4 + brake) {
            told[port] = throttle * 4 + brake;
            fprintf(stderr, "triggers: port %d, layout %x: the throttle is %s, the brake is %s\n", port, layout,
                    throttle < 0 ? "no trigger" : throttle ? "the right trigger" : "the left trigger",
                    brake < 0 ? "no trigger" : brake ? "the right trigger" : "the left trigger");
        }
        // the car, if the game has just read it (a step or two may pass with none: the picture's frames between the world's)
        const TriggerCar &car = g_trigger_car[port];
        const bool known = g_trigger_frame - car.seen <= 3;
        // The user's words of 2026-11-25, build by build: a resistance in ordinary driving was "heavy all the time" (70 / 150 of
        // 255, then 28 / 40..110); "take the triggers' resistance out of the ordinary driving; let there be a resistance only
        // when a tyre is punctured"; then, after a build with a light shake of the throttle at high revs and a drumming on the
        // kerbs: "take all the effects off the triggers but the resistance with a punctured tyre, and make that resistance
        // 40 percent less if that can be done" (it was 90 and 120).
        unsigned gas = 0, stop = 0;
        if (known && car.blown) gas = pad_trigger_resistance(24, 54), stop = pad_trigger_resistance(24, 72);
        // A gear change (the user, 2026-11-26: "a light click on the adaptive triggers when the gears change"; of my questions:
        // the throttle's trigger, at every change, up and down, by hand or by the automatic box, "a short kick"). The trigger's
        // own click, the "weapon" effect, is a stiff stretch of the travel that gives way as the finger goes through it: it
        // answers the finger's move, and a gear changes with the finger still. So the kick is made of time: for 80 ms the
        // trigger resists over all of its travel, wherever the finger holds it, and then is as it was. A gear is one that
        // drives (reverse 0, the first 2 and up); into neutral is no kick, so a change that passes through it is one kick
        // and not two, and no two kicks are nearer than 150 ms.
        static int gear_was[2] = {-1, -1};
        static unsigned long long kick_until[2], kick_last[2];
        const unsigned long long now = GetTickCount64();
        if (known && car.gear >= 0) {
            if (gear_was[port] >= 0 && car.gear != gear_was[port] && car.gear != 1 && now - kick_last[port] >= 150)
                kick_until[port] = now + 80, kick_last[port] = now;
            gear_was[port] = car.gear;
        } else {
            gear_was[port] = -1;
        }
        // (Three builds of 2026-11-26 had the throttle's trigger grow heavy near the engine's top: from the red line, 30 to 110;
        // over the last 20 % of the revs, 70 to 253; over the last 10 %, 50 to 100. The user took it out: "its effect and the
        // gear change lie on top of one another; better leave only the gear change". The engine's speed and its top are
        // still read above and not used.)
        // The kick, by the user's hand, build by build: 130 for 60 ms, 70, 40 for 40 ms, 30 for 60 ms, 20, 15 ("too little"), 20
        // on both pedals' triggers, 18, and now 20 for 80 ms. It does not lighten a trigger that resists more already.
        if (now < kick_until[port]) {
            const unsigned kick = pad_trigger_resistance(0, 20);
            if ((gas >> 16 & 255) < 20) gas = kick;
            if ((stop >> 16 & 255) < 20) stop = kick;
        }
        if (throttle >= 0) want[port][throttle] = gas;
        if (brake >= 0 && brake != throttle) want[port][brake] = stop;
    }
    g_trigger_frame++;
    window_triggers(want);
}

// GenerateJoyEvents (0x153e48), once a frame: the handlers of a port whose layout word the port has changed, tied to their buttons anew
// (the list is the Joystick's own: head at +0, each node's next at +0, the Joystick itself its end). HP2_NOLAYOUTTIE=1: as it was.
void HOOK_GenerateJoyEvents__Fv(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NOLAYOUTTIE") != nullptr;
    for (int port = 0; port < 2; port++) {
        if (!g_layout_changed[port] && !g_custom_rebuilt[port]) continue;
        const bool all = g_layout_changed[port];        // the word is another: every handler; else the own layout's events alone
        g_layout_changed[port] = g_custom_rebuilt[port] = false;
        if (off) continue;
        g_pc_ctx = &c;
        const u32 joy = 0x2f9530 + (u32)port * 0xcc;
        int n = 0, tied = 0;
        for (u32 node = LW(joy); node && node != joy && n < 256; node = LW(node), n++)
            if (all || custom::mine(LW(node + 8))) pc_call(0x153c50, joy, node), tied++;       // (+8: the handler's event)
        static int told;
        if (told < 8) told++, fprintf(stderr, "layout: port %d has configuration %x now, %d handlers of %d tied to it\n", port, LW(joy + 0xc8), tied, n);
    }
    adaptive_triggers(c);
    window_radio_frame();
    orig(c);
}

// ---- the gamepad's motors: as soon as the game has set them, and not over the pause menu ------------------------------
// The user, 2026-11-25: "why is the vibration late, and why does it play when the pause menu is open already?"
//
// The game works a pad's two motors out once a frame (UpdatePortRumblers, 0x155d40, from MainLoop after the world's step: two
// tRumblers a port, 20 bytes each at 0x2fa7c8 {envelope, time, scale, value, value before}, each playing its envelope by the
// real time step), and SetRumble (0x11d3d8) only notes the two numbers: six bytes a port at 0x2de608 and a "to be sent" word a
// port at gp-23784. They go to the pad from PrepareToGetJoystickData (0x11ca78), which is the next frame's: a frame late.
// Here they go as soon as they are worked out, 1/60 s sooner. The game sends them again a frame later, the same numbers,
// which the pad's thread takes as nothing new.
//
// And an envelope goes on by the real time while the race is paused: a hard hit is up to 1.6 s long (0.8 by twice the
// length), the road's noise and the suspension's sway up to 1.8 s, so the pad went on shaking over the pause menu. When the
// pause comes (the RaceCoordinator's state 6: IsGameFlowPaused, 0x1680b8) the rumblers are emptied and the motors are told
// to stop, as the game's own stop of a port does (0x155e40). What starts in the pause plays as it did: the Controller
// screen's test of the vibration. HP2_RUMBLEASIS=1: the game's own way, for a comparison.
// ---- the motors by the car itself ("Responsive") --------------------------------------------------------------------
// The user, 2026-11-25: "something is still wrong with the vibration ... it does not answer the game's behaviour".
// What the game does with what the car tells it (PortRumble, 0x155e88: the port, a number x of the car's, four numbers
// {threshold, top, scale at the threshold, scale at the top}, an envelope of (time, value) points, and whether it is a hit):
// the heavy motor has ONE player of envelopes a port, the scale stretches an envelope in strength and in time alike, a
// hit takes the player over whatever it plays, and the two that go on (the suspension's sway, the road's noise) are let
// in only if their scale is no less than the one playing. So what was strong a moment ago plays on by itself, 1.2 to 1.8 s
// of fading, and what the car does meanwhile is not heard; a hard crash is 1.6 s; a kerb's bump cuts a crash's fading
// off. On a DualShock 2's slow motor that passed for inertia; a modern pad plays every bit of it.
//
// Here the same calls are taken as they come and worked out anew, with the game's own numbers:
//  - the sway, the noise and a blown tyre's shake are levels: each is what the game's envelope starts at for the car's x now
//    (scale times the first point: for the two the game writes that point itself, 45 or 60 to 200), at once when it rises, and
//    falling to what it is now, or to nothing when the game says no more of it, in 0.15 s of a full motor;
//  - a hit (a crash, the suspension's bottom, a kerb's bump) is the game's envelope played by itself: the strength by the
//    scale, the time by it too but not beyond the envelope's own length when that is half a second or more (a crash: 0.8 s);
//  - all of them together are the largest of them, so one does not cut another off;
//  - the light motor is the game's: 0.15 s of it when a hit's x is over the top.
// The game's own conditions hold: only in a race or its pause, only with the player's Vibration on. The game's player of
// envelopes runs on beside this and its two numbers are not taken (window_rumble_owner). Calibration > Vibration Mode;
// "Original" is the game's own way, with what the block below does for it.
namespace rumble {

const u32 kSway = 0x2b1310, kNoise = 0x2b1320, kBlown = 0x2b1340;      // pRumbleDebugName (gp-21840): which of the car's it is
struct Pulse {
    u32 points = 0, name = 0;
    int count = 0;
    float t = 0, strength = 0, length = 1;
};
struct Port {
    float level[3] = {}, target[3] = {};    // the sway, the noise, a blown tyre
    int quiet[3] = {3, 3, 3};               // frames since the game last said anything of it
    Pulse pulse[4];
    float small = 0;                        // seconds of the light motor left
};
Port g_port[2];

float real(u32 at)
{
    const u32 w = LW(at);
    float f;
    memcpy(&f, &w, sizeof f);
    return f;
}
bool responsive(u32 port)
{
    static const bool as_is = getenv("HP2_RUMBLEASIS") != nullptr;
    return !as_is && port < 2 && g_cfg.pad_vibration_mode[port] != 0;
}
// an envelope's value at a time: straight lines between its points, nothing outside them
float value(const Pulse &p, float at)
{
    for (int i = 0; i + 1 < p.count; i++) {
        const float t0 = real(p.points + (u32)i * 8), t1 = real(p.points + (u32)i * 8 + 8);
        if (at < t0 || at >= t1 || t1 <= t0) continue;
        const float v0 = real(p.points + (u32)i * 8 + 4), v1 = real(p.points + (u32)i * 8 + 12);
        return v0 + (v1 - v0) * (at - t0) / (t1 - t0);
    }
    return -1;
}

}   // namespace rumble

void HOOK_PortRumble__FifPCfP9tEnvelopeb(Ctx &c, void (*orig)(Ctx &))
{
    using namespace rumble;
    const u32 port = c.r[4].w[0], coeffs = c.r[5].w[0], envelope = c.r[6].w[0], gp = c.r[28].w[0];
    const bool hit = c.r[7].w[0] != 0;
    const float x = c.f[12].f;
    const u32 name = LW(gp - 21840);
    orig(c);
    if (!responsive(port)) return;
    if (LW(gp - 21424)) {                       // InGameFlag: then only the race itself (3) and its pause (6)
        const u32 coordinator = LW(gp - 22216), state = coordinator ? LW(coordinator) : 0;
        if (state != 3 && state != 6) return;
    }
    bool on;                                    // the player's Vibration: the race's player, or the menus' settings (Fred)
    if (LW(gp - 21420) != 3) {
        const u32 player = LW(gp - 20936 + (port ? 4u : 0u));
        on = player && LB(player + 33) != 0;
    } else {
        on = LB(0x2fc050 + (port ? 1744u : 0u) + 0x10738 + 1605) != 0;
    }
    Port &p = g_port[port];
    const int channel = name == kSway ? 0 : name == kNoise ? 1 : name == kBlown ? 2 : -1;
    const float c0 = real(coeffs), c1 = real(coeffs + 4), c2 = real(coeffs + 8), c3 = real(coeffs + 12);
    const u32 points = LW(envelope);
    const int count = (int)LW(envelope + 4);
    if (!on || x < c0 || c1 <= c0 || !points || count < 2 || count > 16) {
        if (channel >= 0) p.target[channel] = 0, p.quiet[channel] = 0;
        return;
    }
    const float scale = ((x > c1 ? c1 : x) - c0) / (c1 - c0) * (c3 - c2) + c2;
    if (hit && x > c1) p.small = 0.15f;
    if (channel >= 0) {
        const float v = scale * real(points + 4);
        p.target[channel] = v > 255 ? 255 : v < 0 ? 0 : v;
        p.quiet[channel] = 0;
        return;
    }
    Pulse *slot = &p.pulse[0];                  // the one of this name, else a free one, else the one furthest through
    for (Pulse &q : p.pulse) {
        if (q.points && q.name == name) {
            slot = &q;
            break;
        }
        if (!q.points ? slot->points != 0 : slot->points && q.t / q.length > slot->t / slot->length) slot = &q;
    }
    slot->points = points, slot->count = count, slot->name = name;
    slot->t = 0, slot->strength = scale;
    slot->length = real(points + (u32)(count - 1) * 8) >= 0.5f && scale > 1.0f ? 1.0f : scale;
    if (slot->length < 0.05f) slot->length = 0.05f;
}

// ---- the gamepad's motors: as soon as the game has set them, and not over the pause menu ------------------------------
// (the comment above this block, of the morning of 2026-11-25, tells the game's own way: UpdatePortRumblers once a frame by the
// real time step, SetRumble's two numbers and its "to be sent" word, a frame late through PrepareToGetJoystickData.)
// For a player whose Vibration Mode is Original the game's numbers go to the pad as soon as they are worked out, and the
// game's rumblers are emptied when the pause comes. For a player whose mode is Responsive the motors are worked out here
// from what HOOK_PortRumble took, by the same real time step, and stop with the pause the same way.
void HOOK_UpdatePortRumblers__Fv(Ctx &c, void (*orig)(Ctx &))
{
    using namespace rumble;
    static const bool as_is = getenv("HP2_RUMBLEASIS") != nullptr;
    if (as_is) {
        window_rumble_owner(0, false);
        window_rumble_owner(1, false);
        orig(c);
        return;
    }
    const u32 gp = c.r[28].w[0], kRumblers = 0x2fa7c8, kMotors = 0x2de608, pending = gp - 23784;
    const u32 coordinator = LW(gp - 22216);
    const bool paused = coordinator && LW(coordinator) == 6;
    static bool was_paused;
    if (paused && !was_paused)
        for (u32 port = 0; port < 2; port++) {
            for (u32 r = kRumblers + port * 40; r < kRumblers + port * 40 + 40; r += 20) SW(r, 0), SW(r + 12, 0), SW(r + 16, 0);
            SB(kMotors + port * 6, 0);          // SetRumble(port, 0, 0)
            SB(kMotors + port * 6 + 1, 0);
            SW(pending + port * 4, 1);
            g_port[port] = Port();
        }
    was_paused = paused;
    orig(c);
    float dt = real(gp - 19596);                // RealTimeElapsed
    if (!(dt > 0)) dt = 0;
    if (dt > 0.1f) dt = 0.1f;
    for (u32 port = 0; port < 2; port++) {
        const bool own = responsive(port);
        window_rumble_owner((int)port, own);
        if (!own) {
            g_port[port] = Port();
            if (LW(pending + port * 4)) window_rumble_port((int)port, LB(kMotors + port * 6), LB(kMotors + port * 6 + 1));
            continue;
        }
        Port &p = g_port[port];
        float big = 0;
        for (int k = 0; k < 3; k++) {
            if (p.quiet[k] < 3) p.quiet[k]++;
            else p.target[k] = 0;               // the game says nothing of it any more
            const float down = p.level[k] - dt * (255.0f / 0.15f);
            p.level[k] = p.target[k] > down ? p.target[k] : down;
            if (p.level[k] > big) big = p.level[k];
        }
        for (Pulse &q : p.pulse) {
            if (!q.points) continue;
            const float v = value(q, q.t / q.length);
            if (v < 0) {
                q.points = 0;                   // played through
                continue;
            }
            if (v * q.strength > big) big = v * q.strength;
            q.t += dt;
        }
        const bool small = p.small > 0;
        if (small) p.small -= dt;
        const u32 type = LB(0x330350 + port);   // CurrentJoystickTypes: the motors are a DualShock's (CanRumble, 0x11d3b0)
        if (type != 0x73 && type != 0x79) big = 0;
        window_rumble_own((int)port, small && big >= 0 && (type == 0x73 || type == 0x79) ? 255 : 0, big > 255 ? 255 : (int)big);
    }
}

// ---- a layout of the player's own ("Custom") ---------------------------------------------------------------------------
// The user, 2026-11-25: "a Manual layout for every gamepad, so that the players set the controls themselves ... in
// Configuration, at the end, after all the layouts ... when the editing is done the buttons are shown on that layout".
//
// A layout of the game's is nothing but its number in the table of scanners (ScannerConfig, 36 bytes, 230 of them at 0x2dc500:
// work/input_rework/docs/joystick_module.md): each entry says "for these layouts this event is that button, read this way", and
// FindScannerConfig (0x155138: the event, the pad's type, the layout chosen) gives the first entry of an event that holds the
// layout. The table is full and has no room, so the two new layouts (0x3c player 1's, 0x3d player 2's: ps2.cpp puts them
// last in the DualShock 2's list, and the Configuration screen comes to them after the game's own) have their entries here,
// in memory of the port's, made from what the player chose (hp2.ini, pcconfig.h); FindScannerConfig is answered from them for
// the race's events, and for everything else (the menus, the replay's buttons) as layout A is. So the game's own scanners read
// the player's buttons, by the game's own rules: the handlers, the replays and the demos know no difference, and the
// Configuration screen and the hints draw the buttons of this layout as they draw any other's (the glyph is in the entry).
//
// What an entry is, by what the thing is (the scanners: Analog 0x154e48, DigitalUpOrDown 0x1547e8, DigitalDown 0x1546b0,
// DigitalSteer 0x154be8; the events' numbers are the game's):
//  - steering: the left stick, STEER_ANALOG (112) as layout A has it; or two buttons, STEER (111), the D-pad's scanner; or
//    both at once, as the game's own layouts have the stick and the D-pad;
//  - the right stick, by the page's Right Stick row: the pedals, the game's "alternate" throttle and brake (115, 118: its
//    upper and lower half); or the camera, which is no event of the game's at all (the stick camera, below); or nothing;
//  - throttle, brake: analog, one of the two triggers each, its pressure byte through the analog scanner (114, 117: how far
//    it is pressed), or, digital, any button, the button itself (113, 116, value 255). The page keeps analog pedals on
//    the triggers (pcsettings.cpp); a button with no pressure byte (R3, L3, Select) would be digital whatever is chosen;
//  - the handbrake: the button itself, all or nothing (121, value 255), whatever the pedals are (the user, 2026-11-25: "the
//    handbrake is always a button pressed all the way");
//  - held things (the gears 123 / 124, look back 94, the horn 126, reset 125) and presses (the view 93, boost 127, the HUD 130):
//    the button alone;
//  - the zone cameras (95 / 96, and a cop's calls 129 / 128 on the same): the game's way, as its layouts with the stick and the
//    D-pad both steering have it, Change View's button held and then a gear's button pressed; or a button each. The game's
//    way is the game's entries with the player's buttons: the zones have the view's button as a shift that must be held, the
//    gears have it as one that must be up, and the view changes when its button is let go, not when it goes down.
// A thing with no button has no entry: the game takes that as "this layout has no button for it". Pause (131) and SKIP (132)
// are not the layout's: Start and Cross, as in A.
namespace custom {

const u32 kAnalog = 0x154e48, kUpOrDown = 0x1547e8, kDown = 0x1546b0, kSteer = 0x154be8;
// by PcButton: the button's bit in the pad's data, its pressure byte's bit (0: it has none), its glyph in the game's font
const struct { u8 bit, pressure, glyph; } kButton[PCB_COUNT + 1] = {
    {20, 80, 130}, {22, 88, 131}, {23, 72, 132}, {21, 64, 133},         // Up Down Left Right
    {30, 112, 134}, {31, 120, 136}, {29, 104, 137}, {28, 96, 135},      // Cross Square Circle Triangle
    {26, 128, 138}, {27, 136, 139}, {24, 144, 140}, {25, 152, 141},     // L1 R1 L2 R2
    {18, 0, 143}, {19, 0, 128}, {16, 0, 129},                           // R3 Start Select
    {17, 0, 142}};                                                      // L3 (PC_CUSTOM_L3: window_pad hands it on for this layout)
const u32 kFirst = 93, kLast = 130;         // the events' span; of it the race's own are the layout's (mine, below)
// The race's events, for which a layout of the player's own answers itself: the cameras and the zones (93..96) and the car's
// (111..130). Between them are the slow motion and the warp, which no pad has (97, 98), and the replay screen's buttons
// (99..110), which are every layout's alike and are answered as layout A.
bool mine(u32 event) { return (event >= 93 && event <= 96) || (event >= 111 && event <= 130); }
u32 g_base[3];                              // a layout's entries (player 1's own, player 2's, the modern one), one for each event from kFirst on
bool g_has[3][kLast - kFirst + 1];

// What a layout is made from: a player's own choices (pcconfig.h, the page of the layout), or the modern layout's, which are
// nobody's to change: a player's own layout as it comes (PcConfig::default_custom, which says what it is; the user,
// 2026-11-25: "take layout I as the default of layout J").
struct Setup {
    int b[PCC_COUNT];
    int steer, pedals_digital, right_stick, zone_buttons;
};
Setup setup(int p)
{
    Setup s;
    if (p < 2) {
        memcpy(s.b, g_cfg.custom[p], sizeof s.b);
        s.steer = g_cfg.custom_steer[p], s.pedals_digital = g_cfg.custom_pedals_digital[p];
        s.right_stick = g_cfg.custom_right_stick[p], s.zone_buttons = g_cfg.custom_zone_buttons[p];
        return s;
    }
    static const PcConfig modern;           // (its constructor is default_custom for both players)
    memcpy(s.b, modern.custom[0], sizeof s.b);
    s.steer = modern.custom_steer[0], s.pedals_digital = modern.custom_pedals_digital[0];
    s.right_stick = modern.custom_right_stick[0], s.zone_buttons = modern.custom_zone_buttons[0];
    return s;
}

void entry(int p, u32 event, u32 scan, int polarity, int shift_polarity, int button, int shift, int value, int axis, int glyph, int shift_glyph)
{
    const u32 a = g_base[p] + (event - kFirst) * 36;
    for (u32 k = 0; k < 36; k += 4) SW(a + k, 0);
    SB(a, (u8)(PC_CUSTOM_LAYOUT + (u32)p));     // +0: the layouts it is for
    SW(a + 8, event);
    SW(a + 12, scan);
    SB(a + 16, (u8)polarity);
    SB(a + 17, (u8)shift_polarity);
    SB(a + 18, (u8)button);
    SB(a + 19, (u8)shift);
    SB(a + 20, (u8)value);
    SB(a + 21, (u8)axis);
    SW(a + 24, (u32)glyph);
    SW(a + 28, (u32)shift_glyph);
    g_has[p][event - kFirst] = true;
}

void build(int p)
{
    if (!g_base[p]) return;
    memset(g_has[p], 0, sizeof g_has[p]);
    for (u32 k = 0; k < (kLast - kFirst + 1) * 36; k += 4) SW(g_base[p] + k, 0);       // (an empty entry has no scanner: not read)
    const Setup s = setup(p);
    const auto has = [&s](int action) {
        const int b = s.b[action];
        return b >= 0 && b <= PC_CUSTOM_L3 && b != PCB_START ? b : -1;
    };
    if (s.steer != 1) entry(p, 112, kAnalog, 1, 0, 48, 0, 0, 1, 148, 0);     // the left stick's X, calibration 1
    if (s.steer != 0) {
        const int l = has(PCC_STEER_LEFT), r = has(PCC_STEER_RIGHT);
        const bool dpad = l == PCB_LEFT && r == PCB_RIGHT;      // (the D-pad's own glyph of the two)
        if (l >= 0 && r >= 0) entry(p, 111, kSteer, 1, 1, kButton[l].bit, kButton[r].bit, 0, 0, dpad ? 153 : kButton[l].glyph, dpad ? 0 : kButton[r].glyph);
    }
    const auto pedal = [&](int action, u32 analog, int axis, u32 digital) {
        const int b = has(action);
        if (b < 0) return;
        if (!s.pedals_digital && kButton[b].pressure) entry(p, analog, kAnalog, 1, 0, kButton[b].pressure, 0, 0, axis, kButton[b].glyph, 0);
        else entry(p, digital, kUpOrDown, 1, 0, kButton[b].bit, 0, 255, 0, kButton[b].glyph, 0);
    };
    pedal(PCC_ACCEL, 114, 3, 113);
    pedal(PCC_BRAKE, 117, 2, 116);
    if (const int b = has(PCC_HANDBRAKE); b >= 0) entry(p, 121, kUpOrDown, 1, 0, kButton[b].bit, 0, 255, 0, kButton[b].glyph, 0);
    if (s.right_stick == 1) {
        entry(p, 115, kAnalog, 1, 0, 40, 0, 1, 3, 150, 0);     // the right stick's Y: its upper half the throttle
        entry(p, 118, kAnalog, 1, 0, 40, 0, 2, 2, 151, 0);     // its lower half the brake
    }
    const auto button = [&](int action, u32 event, u32 scan) {
        const int b = has(action);
        if (b >= 0) entry(p, event, scan, 1, 0, kButton[b].bit, 0, 0, 0, kButton[b].glyph, 0);
    };
    button(PCC_LOOK_BACK, 94, kUpOrDown);
    button(PCC_HORN, 126, kUpOrDown);
    button(PCC_RESET, 125, kUpOrDown);
    button(PCC_BOOST, 127, kDown);
    button(PCC_HUD, 130, kDown);
    if (s.zone_buttons) {
        button(PCC_SHIFT_UP, 123, kUpOrDown);
        button(PCC_SHIFT_DOWN, 124, kUpOrDown);
        button(PCC_VIEW, 93, kDown);
        button(PCC_ZONE_FREEZE, 95, kDown);
        button(PCC_ZONE_FREEZE, 129, kDown);        // a cop's call for the helicopter
        button(PCC_ZONE_ZOOM, 96, kDown);
        button(PCC_ZONE_ZOOM, 128, kDown);          // and for a road block
    } else {
        // the game's way: the view's button is the shift
        const int view = has(PCC_VIEW), up = has(PCC_SHIFT_UP), down = has(PCC_SHIFT_DOWN);
        const int held = view >= 0 ? kButton[view].bit : 0, held_glyph = view >= 0 ? kButton[view].glyph : 0;
        if (view >= 0) entry(p, 93, kDown, 0, 0, kButton[view].bit, 0, 0, 0, kButton[view].glyph, 0);      // (polarity 0: as it is let go)
        if (up >= 0) entry(p, 123, kUpOrDown, 1, 0, kButton[up].bit, held, 0, 0, kButton[up].glyph, 0);    // (shift polarity 0: the view's must be up)
        if (down >= 0) entry(p, 124, kUpOrDown, 1, 0, kButton[down].bit, held, 0, 0, kButton[down].glyph, 0);
        if (view >= 0 && down >= 0) {
            entry(p, 95, kDown, 1, 1, kButton[down].bit, held, 0, 0, kButton[down].glyph, held_glyph);     // Zone Freeze
            entry(p, 129, kDown, 1, 1, kButton[down].bit, held, 0, 0, kButton[down].glyph, held_glyph);    // the helicopter
        }
        if (view >= 0 && up >= 0) {
            entry(p, 96, kDown, 1, 1, kButton[up].bit, held, 0, 0, kButton[up].glyph, held_glyph);         // Zone Zoom
            entry(p, 128, kDown, 1, 1, kButton[up].bit, held, 0, 0, kButton[up].glyph, held_glyph);        // a road block
        }
    }
}

}   // namespace custom

bool pc_custom_port(int port) { return pc_port_layout(LW(0x2f9530 + (u32)(port & 1) * 0xcc + 0xc8)); }

void pc_custom_changed(int player)
{
    player &= 1;
    custom::build(player);
    g_custom_rebuilt[player] = true;        // (HOOK_GenerateJoyEvents: an event that had no button may have one now, and the other way)
}

// FindScannerConfig (0x155138: the event, the pad's type, the layout chosen): for a DualShock 2 with a layout of the player's
// own, the port's entry of a race event, or none; anything else as layout A has it.
void HOOK_FindScannerConfigByEvent(Ctx &c, void (*orig)(Ctx &))
{
    const u32 event = c.r[4].w[0], type = c.r[5].w[0], chosen = c.r[6].w[0];
    if (type == 0x79 && pc_port_layout(chosen)) {
        if (custom::mine(event)) {
            const int p = (int)(chosen - PC_CUSTOM_LAYOUT);
            if (!custom::g_base[p]) {
                g_pc_ctx = &c;
                custom::g_base[p] = pc_keep((custom::kLast - custom::kFirst + 1) * 36);
                custom::build(p);
                if (p < 2) fprintf(stderr, "layout: player %d's own layout is made, at %08x\n", p + 1, custom::g_base[p]);
                else fprintf(stderr, "layout: the modern layout is made, at %08x\n", custom::g_base[p]);
            }
            const bool has = custom::g_base[p] && custom::g_has[p][event - custom::kFirst];
            c.r[2].d[0] = has ? (u64)(s64)(s32)(custom::g_base[p] + (event - custom::kFirst) * 36) : 0;
            return;
        }
        c.r[6].d[0] = kKeyboardLayout;      // 0x1e, layout A
    }
    orig(c);
}

// The same by a button's name (0x155360: the name, the type, the layout chosen): the names are the table's, so as layout A
void HOOK_FindScannerConfigByName(Ctx &c, void (*orig)(Ctx &))
{
    if (c.r[5].w[0] == 0x79 && pc_port_layout(c.r[6].w[0])) c.r[6].d[0] = kKeyboardLayout;
    orig(c);
}

// ---- the stick camera: the right stick turns the race's camera around the car -------------------------------------------
// The user, 2026-11-25: "the right stick as the camera, as in modern racing games; into the Custom layout, and the player
// chooses what the right stick is: the throttle and the brake, the camera, or nothing".
//
// The race's camera (DriveCameraMover, its Update at 0x15c880) already turns around the car: that is how it looks back.
// Update takes the car's matrix transposed and turns it about the up axis by the mover's look-back angle (+140, 65536 a full
// turn; 0x8000 is backward, and 0x4000 / 0xc000 to the right / the left are what CalculateLookbackAngle, 0x15c5a8, gives
// for a pursuer beside the car), with bRotateZ (0x11ba18: dst = src * the turn), at two places, one for each kind of view
// (the calls that come back to 0x15d2e0 and 0x15d978); the boom, the height, the walls it must not go through and the
// spring are worked out after that, for whatever angle it is. The angle itself is made inside Update from the look-back
// button's state (+124 the button, +128 how far the turn has got, eased by a cosine: one side only), so it cannot be set
// from outside; the stick's angle is ADDED to it in the call instead: Update's hook says how much, bRotateZ's hook adds it
// to the angle of those two calls and of nothing else (the function is the game's rotation for everything; the generated
// code leaves the return address in ra before a call). The look-back button goes on working, on top of the stick.
//
// Those two turns are made only with the player's look-back option (Player +44, the pause menu's display options) not 0;
// at 0 the game looks back another way and makes no turn. So with the option at 0 the word is 1 for the length of Update
// while the stick is out and the player is not looking back; while the button looks back there, the stick waits.
//
// The stick: where it points is where the camera looks, by how far it is pushed. Up is ahead (nothing), to a side a
// quarter turn at the stick's end, down half a turn: backward. Straight down is half a turn either way, so the side is the
// one the stick was last clearly on. It follows the stick and goes back when the stick is let go, by an exponent (a tenth
// of the way left after about a fifth of a second), the short way round only while the stick is far out (rolled past
// straight down), else back the way it came. One player's stick, one player's camera: both in a split screen.
// Only with a layout of the player's own in use (the port's, the keyboard driving or not: the word is the gamepad's), in a race,
// not in a replay. The stick is read here, from the gamepad: it is no event of the game's, a replay has nothing of it.
static std::atomic<int> g_stick_yaw{0};     // while a race camera's Update runs: what its look-back turn gets added (0: nothing)

// In the cockpit view (Extras > Cockpit View, pcsettings.cpp) the stick turns nothing (the user, 2026-11-27: "block the camera's
// turn by the right stick in the view from inside"): the camera is at the driver's head and the dash is drawn fixed to the car,
// so a turn showed the dash from the side. That view's Update takes the same rigid turn as the bumper's (the call back to
// 0x15d2e0); Player::IsCameraPOVInCar (0x178808) says it is the INCAR POV. The stick is then read as let go, so a turn it had
// eases back to nothing there too, and the next view does not start from an old one. The bumper view keeps the stick.
static int stick_camera(u32 player, float step, bool blocked)
{
    static float yaw[2];                    // a player's turn now, in turns: to the right above 0, -0.5..0.5
    static int side[2] = {1, 1};
    static bool told[2];
    const int p = (int)(LW(player + 8) & 1);
    float x = 0.0f, y = 0.0f, want = 0.0f, amount = 0.0f;
    // (whose stick is the camera: the modern layout's always, a player's own layout's by its Right Stick row)
    const u32 layout = LW(0x2f9530 + (u32)p * 0xcc + 0xc8);
    const bool camera = layout == PC_MODERN_LAYOUT || (pc_custom_layout(layout) && g_cfg.custom_right_stick[layout - PC_CUSTOM_LAYOUT] == 2);
    if (camera && !blocked && pc_racing() && !pc_replay_playing() && window_right_stick(p, x, y)) {
        const float kDead = 0.25f, m = sqrtf(x * x + y * y);
        if (m > kDead) {
            amount = m >= 1.0f ? 1.0f : (m - kDead) / (1.0f - kDead);
            if (fabsf(x) > 0.2f * m) side[p] = x < 0.0f ? -1 : 1;
            want = atan2f(fabsf(x), y) / 6.2831853f * amount * (float)side[p];     // (0 up, a quarter to the side, a half down)
        }
    }
    if (yaw[p] == 0.0f && want == 0.0f) return 0;
    if (!(step > 0.0f)) step = 0.0f;
    if (step > 0.1f) step = 0.1f;
    float d = want - yaw[p];
    if (amount > 0.8f) d -= floorf(d + 0.5f);
    yaw[p] += d * (1.0f - expf(-12.0f * step));
    yaw[p] -= floorf(yaw[p] + 0.5f);
    if (want == 0.0f && fabsf(yaw[p]) < 0.0005f) yaw[p] = 0.0f;
    if (!told[p]) told[p] = true, fprintf(stderr, "camera: player %d's right stick turns the camera\n", p + 1);
    return (int)lroundf(yaw[p] * 65536.0f) & 0xffff;
}

u32 pc_hood_update_begin(u32 mover, u8 *saved);      // Extras > Hood Camera (pcsettings.cpp)
void pc_hood_update_end(u32 mover, u32 player, u32 pov, const u8 *saved, bool looking_back);
void pc_fov_apply(u32 mover, u32 player);          // pcfov.cpp: the field of view's factor (the two views behind the car)

// Which of its places on the car each player's drive camera was last put at (DriveCameraMover +120: 0 the bumper, 1 and 2 behind
// the car, 3 the cockpit, 4 the hood; 10 and on: a shot of Alpha Cameras). All of them are one Camera, so only this tells the renderer that the player has changed the
// view (recomp/renderer/game/views.cpp); taken as Update places the camera, for the key may change the index after it.
static struct { u32 camera; int place; } g_drive_view[2];
int pc_drive_view(u32 camera)                       // -1: not a drive camera
{
    for (const auto &v : g_drive_view)
        if (camera && v.camera == camera) return v.place;
    return -1;
}

namespace game {                                    // Extras > Alpha Cameras (recomp/renderer/game/alpha_cameras.cpp): which of its shots, -1 none
void alpha_cameras_before(u32 mover, u32 player, u8 *key);
int alpha_cameras_after(Ctx &c, u32 mover, u32 player, const u8 *key);
}

void HOOK_DriveCameraUpdate(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 mover = c.r[4].w[0], player = mover ? LW(mover + 28) : 0;
    const bool looking_back = mover && ((LW(mover + 124) << 1) != 0 || (LW(mover + 128) << 1) != 0);   // (the look-back's turn: 0.0 both when not)
    int yaw = 0;
    if (player) {
        const u32 bits = LW(c.r[28].w[0] - 19560);      // the step Update itself goes by
        float step;
        memcpy(&step, &bits, 4);
        const bool in_car = pc_call(0x178808, player) != 0;        // Player::IsCameraPOVInCar: the cockpit view
        yaw = stick_camera(player, step, in_car);
        if (in_car) yaw = 0;
    }
    bool forced = false;
    if (yaw && !LW(player + 44)) {
        if ((LW(mover + 124) << 1) == 0 && (LW(mover + 128) << 1) == 0) SW(player + 44, 1), forced = true;     // (0.0 both: not looking back)
        else yaw = 0;
    }
    g_stick_yaw.store(yaw, std::memory_order_relaxed);
    u8 saved[32];
    const u32 hood = player ? pc_hood_update_begin(mover, saved) : 0;
    void steps60_drive_camera(Ctx &c, void (*orig)(Ctx &));        // recomp/renderer/game/steps60.cpp: what it adds a step, by the step's length
    u8 key[144];
    game::alpha_cameras_before(mover, player, key);
    steps60_drive_camera(c, orig);
    const int shot = game::alpha_cameras_after(c, mover, player, key);
    if (player) pc_hood_update_end(mover, player, hood, saved, looking_back || shot >= 0);
    if (player && shot < 0) pc_fov_apply(mover, player);
    if (player) g_drive_view[LW(player + 8) & 1] = {LW(mover + 24), shot >= 0 ? 10 + shot : (int)LW(mover + 120)};
    g_stick_yaw.store(0, std::memory_order_relaxed);
    if (forced) SW(player + 44, 0);
}

void HOOK_RotateZ(Ctx &c, void (*orig)(Ctx &))
{
    if (const int yaw = g_stick_yaw.load(std::memory_order_relaxed)) {
        const u32 back = c.r[31].w[0];
        if (back == 0x15d2e0 || back == 0x15d978) c.r[6].d[0] = (u64)((c.r[6].w[0] + (u32)yaw) & 0xffff);
    }
    orig(c);
}

// The buttons' sheet four times its size, for the GPU (native_tex.cpp takes it in place of BUTTONSOUT, made again with each
// paint: pc_replay_bar_stamp). The keyboard's keys are drawn at that size, their names in FONT_A's sheet made four times its size
// when that is there (data\replace\font_a.png with its layout, pcmenu.cpp); the gamepads' cells are their pictures from PAD_ICONS
// (2026-12-09, pad_icons); every other cell is the small sheet made larger as it is.
static std::vector<u32> g_btn_hi;
static int g_btn_hw, g_btn_hh;
const u32 *pc_buttons_hires(int &w, int &h)
{
    if (g_btn_hi.empty()) return nullptr;
    w = g_btn_hw, h = g_btn_hh;
    return g_btn_hi.data();
}

u32 pc_texture_crc(u32 info);     // native_tex.cpp: the crc a texture's replacement is named by

namespace {

const u32 FindFont = 0x13fe18;              // FindFont(hash)
const u32 FontTexture = 0x1400f8;           // Font::GetTextureInfo(font)
const u32 UpdateAllText = 0x141648;         // FlailerUpdateLanguageText()

// A help character's glyph is the byte of this table (0x2f09c0), from 0x80 on
const char kGlyphOf[30 + 1] = "abdefgijhknolm3wpv\x92uqrtscx2yz1";

// 16 colours, RGBA with the GS's alpha (0x80 opaque)
const u8 kPal[16][4] = {
    {0, 0, 0, 0},         {0, 0, 0, 0x30},         {0x28, 0x28, 0x28, 0x80}, {0x50, 0x50, 0x50, 0x80},
    {0x80, 0x80, 0x80, 0x80}, {0xb8, 0xb8, 0xb8, 0x80}, {0xff, 0xff, 0xff, 0x80}, {0x30, 0xa0, 0x30, 0x80},
    {0xd0, 0x30, 0x30, 0x80}, {0x30, 0x68, 0xd8, 0x80}, {0xd8, 0xb0, 0x10, 0x80}, {0x98, 0xd0, 0x98, 0x80},
    {0xe8, 0x98, 0x98, 0x80}, {0x98, 0xb4, 0xec, 0x80}, {0xec, 0xd8, 0x88, 0x80}, {0, 0, 0, 0x80},
};

struct Rgba { float r, g, b, a; };
const Rgba WHITE = {255, 255, 255, 128}, CAP = {0x28, 0x28, 0x28, 128}, EDGE = {0xb8, 0xb8, 0xb8, 128};

// the nibble of (x, y) in a 4-bit texture stored for an upload as PSMCT32 (Is32BitSwizzelled)
u32 swizzled4(int w, int x, int y)
{
    int page_y = y >> 7, py = y & 127, block_y = py >> 4, cy = py & 15, col = cy >> 2;
    int swap = ((cy >> 1) & 1) ^ (col & 1);
    int page_x = x >> 7, px = x & 127, block_x = px >> 5, cx = px & 31;
    return (u32)(page_y * 128 * w + col * 8 * w + (cy & 1) * 4 * w + block_y * 64 + ((cy >> 1) & 1) + page_x * 512 +
                 block_x * 32 * w + ((cx >> 3) & 1) * 2 + ((cx >> 4) & 1) * 4 + (cx & 1) * 8 + ((cx >> 1) & 1) * 16 +
                 (((cx >> 2) & 1) ^ swap) * 32);
}

struct Sheet {
    u32 pixels = 0, palette = 0;
    int w = 0;
    bool load(u32 font)
    {
        u32 ti = font ? pc_call(FontTexture, font) : 0;
        if (!ti || LB(ti + 0x28) != 4 || !LW(ti + 0x90)) return false;
        pixels = LW(ti + 0x90);
        palette = LW(ti + 0x94);
        w = LH(ti + 0x24);
        return palette != 0;
    }
    int get(int x, int y) const
    {
        u32 n = swizzled4(w, x, y);
        u8 b = LB(pixels + n / 2);
        return n & 1 ? b >> 4 : b & 15;
    }
    void set(int x, int y, int v) const
    {
        u32 n = swizzled4(w, x, y), a = pixels + n / 2;
        u8 b = LB(a);
        SB(a, (u8)(n & 1 ? (b & 0x0f) | v << 4 : (b & 0xf0) | v));
    }
};

float glyph_f(u32 g, int off)
{
    u32 t = LW(g + off);
    float f;
    memcpy(&f, &t, 4);
    return f;
}

// a glyph record of a font: x +4, y +8, width +12, height +16, advance +20
u32 font_glyph(u32 font, unsigned char ch) { return LW(font + 8 + ch * 4u); }

// FONT_A's sheet four times its size: a picture in data\replace (font_a@<crc>.png, font_a.png), else the port's own for the disc's
// sheet (port_fonts.h, in the exe). Used only with its layout in force (pc_glyph_game). Since the sheets went into the exe (2026-12-03)
// this looked for data\replace\font_a.png alone, found nothing, and the keys' names came from the game's small sheet by its own
// tight steps: "Esc", "Spc" with their letters run together (the user's picture of the Russian disc, 2026-12-08).
struct BigLetters {
    std::vector<u8> rgba;
    int w = 0, h = 0, k = 0;
};

const BigLetters &big_letters(u32 font, int small_w)
{
    static std::map<u32, BigLetters> by_crc;
    const u32 info = font ? LW(font + 1044) : 0;                // the font's TextureInfo (Font::GetTextureInfo keeps it here)
    const u32 crc = info ? pc_texture_crc(info) : 0;
    auto found = by_crc.find(crc);
    if (found != by_crc.end()) return found->second;
    BigLetters &b = by_crc[crc];
    const char *env = getenv("HP2_REPLACE");
    const std::string dir = env && *env ? std::string(env) + "/" : host_exe_dir() + "data/replace/";     // ('/': Windows takes it, Android only it)
    char exact[32];
    snprintf(exact, sizeof exact, "font_a@%08x.png", crc);
    const char *why = "";
    bool got = false;
    for (const std::string &path : {dir + exact, dir + "font_a.png"})
        if (!got && FILE_THERE(path.c_str())) got = png_read::load(path, b.rgba, b.w, b.h, why);
    for (const PortFont &pf : kPortFonts)
        if (!got && crc && pf.crc == crc && !strcmp(pf.name, "font_a")) {
            const uint8_t *p;
            size_t n;
            if (host_resource(pf.png, p, n)) got = png_read::load_bytes(std::vector<uint8_t>(p, p + n), b.rgba, b.w, b.h, why);
        }
    if (got && small_w > 0 && b.w % small_w == 0) b.k = b.w / small_w;
    return b;
}

// a key's cap was drawn in the cell (draw_key, the keyboard's stick): the keyboard's, drawn again at four times the size
bool g_cell_key;

// one icon, drawn here and then written with the nearest of the 16 colours; k pixels of px to one of the sheet (1: the game's
// sheet in memory, 4: the GPU's picture), the shapes' sizes in the sheet's pixels either way
struct Cell {
    int w, h, k;
    std::vector<Rgba> px;
    Cell(int w_, int h_, int k_ = 1) : w(w_), h(h_), k(k_), px((size_t)(w_ * k_) * (size_t)(h_ * k_), Rgba{0, 0, 0, 0}) {}

    void blend(int x, int y, const Rgba &c, float cov)      // x, y: px's own pixels
    {
        if (x < 0 || y < 0 || x >= w * k || y >= h * k) return;
        Rgba &d = px[(size_t)(y * w * k + x)];
        float a = c.a / 128 * cov, da = d.a / 128, out = a + da * (1 - a);
        if (out <= 0) return;
        d.r = (c.r * a + d.r * da * (1 - a)) / out;
        d.g = (c.g * a + d.g * da * (1 - a)) / out;
        d.b = (c.b * a + d.b * da * (1 - a)) / out;
        d.a = out * 128;
    }

    // a shape by a point test, four samples a side
    void fill(const std::function<bool(float, float)> &inside, const Rgba &c)
    {
        for (int y = 0; y < h * k; y++)
            for (int x = 0; x < w * k; x++) {
                int n = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++)
                        if (inside((x + (sx + 0.5f) / 4) / k, (y + (sy + 0.5f) / 4) / k)) n++;
                if (n) blend(x, y, c, n / 16.0f);
            }
    }

    void round_rect(float x0, float y0, float x1, float y1, float r, const Rgba &c)
    {
        fill([=](float x, float y) {
            float dx = std::fmax(std::fmax(x0 + r - x, x - (x1 - r)), 0.0f);
            float dy = std::fmax(std::fmax(y0 + r - y, y - (y1 - r)), 0.0f);
            return dx * dx + dy * dy <= r * r;
        }, c);
    }

    void triangle(float ax, float ay, float bx, float by, float cx, float cy, const Rgba &col)
    {
        fill([=](float x, float y) {
            float d1 = (x - bx) * (ay - by) - (ax - bx) * (y - by);
            float d2 = (x - cx) * (by - cy) - (bx - cx) * (y - cy);
            float d3 = (x - ax) * (cy - ay) - (cx - ax) * (y - ay);
            return !((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0));
        }, col);
    }

    // text centered at (cx, cy) in the game's FONT_A, as large as fits the width; at four times the size from FONT_A's large
    // sheet when there is one with its layout in force (its rectangles and advances then the ones in memory), else from the
    // game's sheet by the game's rectangles
    void text(const Sheet &sheet, u32 font, const std::string &s, float cx, float cy, float max_w, float max_scale,
              const Rgba &c)
    {
        const BigLetters &bl = big_letters(font, sheet.w);
        float r[5];
        bool big = k > 1 && bl.k > 0;
        for (unsigned char ch : s)
            if (u32 g = font_glyph(font, ch)) big = big && pc_glyph_game(g, r);
        auto rect = [&](u32 g, float out[5]) {
            pc_glyph_game(g, out);
            if (big)
                for (int i = 0; i < 5; i++) out[i] = glyph_f(g, 4 + 4 * i);
        };
        float total = 0;
        for (unsigned char ch : s)
            if (u32 g = font_glyph(font, ch)) rect(g, r), total += r[4];
        if (total <= 0) return;
        float scale = std::fmin(max_scale, max_w / total), pen = cx - total * scale / 2;
        for (unsigned char ch : s) {
            u32 g = font_glyph(font, ch);
            if (!g) continue;
            rect(g, r);
            float gx = r[0], gy = r[1], gw = r[2], gh = r[3];
            float top = cy - gh * scale / 2;
            for (int y = (int)std::floor(top * k); y < std::ceil((top + gh * scale) * k); y++)
                for (int x = (int)std::floor(pen * k); x < std::ceil((pen + gw * scale) * k); x++) {
                    float sum = 0;
                    for (int sy = 0; sy < 3; sy++)
                        for (int sx = 0; sx < 3; sx++) {
                            const float tx = gx + ((x + (sx + 0.5f) / 3) / k - pen) / scale;
                            const float ty = gy + ((y + (sy + 0.5f) / 3) / k - top) / scale;
                            if (tx < gx || ty < gy || tx >= gx + gw || ty >= gy + gh) continue;
                            // the letter, not its black outline: light times alpha
                            if (big) {
                                const int X = (std::min)((int)(tx * bl.k), bl.w - 1), Y = (std::min)((int)(ty * bl.k), bl.h - 1);
                                const u8 *p = &bl.rgba[((size_t)Y * bl.w + X) * 4];
                                sum += p[3] / 255.0f * std::fmin(p[0] / 222.0f, 1.0f);
                            } else {
                                u32 e = sheet.palette + (u32)sheet.get((int)tx, (int)ty) * 4;
                                sum += LB(e + 3) / 128.0f * std::fmin(LB(e) / 222.0f, 1.0f);
                            }
                        }
                    if (sum > 0) blend(x, y, c, std::fmin(sum / 9, 1.0f));
                }
            pen += r[4] * scale;
        }
    }

    // into the large sheet, at the cell's place there (k of its pixels to one of the small sheet)
    void store_hi(int x0, int y0) const
    {
        for (int y = 0; y < h * k; y++)
            for (int x = 0; x < w * k; x++) {
                const int X = x0 * k + x, Y = y0 * k + y;
                if (X < 0 || Y < 0 || X >= g_btn_hw || Y >= g_btn_hh) continue;
                const Rgba &p = px[(size_t)(y * w * k + x)];
                auto b8 = [](float v) { return (u32)std::lround(std::fmin(std::fmax(v, 0.0f), 255.0f)); };
                g_btn_hi[(size_t)Y * g_btn_hw + X] = b8(p.r) | b8(p.g) << 8 | b8(p.b) << 16 | (u32)std::lround(std::fmin(std::fmax(p.a, 0.0f), 128.0f)) << 24;
            }
    }

    void store(const Sheet &sheet, int x0, int y0, const u8 *pal = nullptr) const
    {
        const u8 (*kPal)[4] = pal ? (const u8 (*)[4])pal : ::kPal;       // another palette of 16: the disc's own
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const Rgba &p = px[(size_t)(y * w + x)];
                int best = 0;
                float best_d = 1e30f;
                for (int i = 0; i < 16; i++) {
                    float da = (p.a - kPal[i][3]) * 2, dr = p.r - kPal[i][0], dg = p.g - kPal[i][1], db = p.b - kPal[i][2];
                    // the colour of a nearly transparent pixel does not show
                    float k = std::fmin(p.a, (float)kPal[i][3]) / 128;
                    float d = da * da + k * (dr * dr + dg * dg + db * db);
                    if (d < best_d) best_d = d, best = i;
                }
                sheet.set(x0 + x, y0 + y, best);
            }
    }
};

std::string key_label(int vk)
{
    static const struct { int vk; const char *name; } kShort[] = {
        {0x08, "Bksp"}, {0x0D, "Ent"}, {0x14, "Caps"}, {0x20, "Spc"}, {0x21, "PgUp"}, {0x22, "PgDn"}, {0x2D, "Ins"},
        {0x2E, "Del"}, {0xA0, "Shft"}, {0xA1, "Shft"}, {0xA2, "Ctrl"}, {0xA3, "Ctrl"}, {0xA4, "Alt"}, {0xA5, "Alt"}};
    for (auto &k : kShort)
        if (k.vk == vk) return k.name;
    if (vk >= 0x60 && vk <= 0x69) return "N" + std::to_string(vk - 0x60);
    return pc_key_name(vk).substr(0, 4);
}

void arrow(Cell &c, int dir, float cx, float cy, float r, const Rgba &col)        // 0 up, 1 down, 2 left, 3 right
{
    if (dir == 0) c.triangle(cx, cy - r, cx - r, cy + r * 0.8f, cx + r, cy + r * 0.8f, col);
    if (dir == 1) c.triangle(cx, cy + r, cx - r, cy - r * 0.8f, cx + r, cy - r * 0.8f, col);
    if (dir == 2) c.triangle(cx - r, cy, cx + r * 0.8f, cy - r, cx + r * 0.8f, cy + r, col);
    if (dir == 3) c.triangle(cx + r, cy, cx - r * 0.8f, cy - r, cx - r * 0.8f, cy + r, col);
}

void key_cap(Cell &c)
{
    g_cell_key = true;
    c.round_rect(1, 3, 25, 25, 4, EDGE);
    c.round_rect(2, 4, 24, 24, 3, CAP);
}

// a keyboard key: the cap, and an arrow or the key's name
void draw_key(Cell &c, const Sheet &ft, u32 font, int vk)
{
    key_cap(c);
    if (vk >= 0x25 && vk <= 0x28) {
        static const int dir[4] = {2, 0, 3, 1};     // VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN
        arrow(c, dir[vk - 0x25], 13, 14, 6, WHITE);
    } else if (vk == 0x0D) {
        // Enter: the return sign (a stem down at the right, a bar back to the left, its head pointing left) in place of "Ent"
        // (the user, 2026-12-02)
        c.fill([](float x, float y) { return x >= 17.25f && x <= 19.25f && y >= 8.75f && y <= 16.25f; }, WHITE);
        c.fill([](float x, float y) { return x >= 10.75f && x <= 19.25f && y >= 14.25f && y <= 16.25f; }, WHITE);
        c.triangle(6.75f, 15.25f, 11.25f, 11.25f, 11.25f, 19.25f, WHITE);
    } else {
        c.text(ft, font, vk ? key_label(vk) : "-", 13, 14, 20, 0.9f, WHITE);
    }
}

// the gamepad button the cell was drawn for (draw_pad's name; empty: none), for its picture from PAD_ICONS
std::string g_cell_pad;

// ---- the gamepads' pictures (the user, 2026-12-09: "let's try to put these icons in"): PAD_ICONS in speed.rc, made by
// work/nshots/padicons/make_atlas.py from NFS-XtendedInput's button textures (by Aero_, MIT: data/logo/PAD_ICONS_LICENSE.txt), made
// dark inside with the white symbols as the user chose. Rows: Xbox, PlayStation, Nintendo; 25 slots of 104 x 104 a row, in this order:
// A B X Y (by the letter, the PlayStation's Cross Circle Square Triangle), LB RB LT RT, Back Start, the sticks' presses, the D-pad's
// four and the bare D-pad, then the left stick's up-down, up, down, left-right and the right's the same. They go over the drawn ones
// in the large sheet, and into the small one in its 16 colours.
const int kPadSlots = 25, kPadIcon = 104;

int pad_slot_of_name(const std::string &n)
{
    static const struct { const char *n; int s; } k[] = {
        {"A", 0}, {"B", 1}, {"X", 2}, {"Y", 3}, {"LB", 4}, {"L", 4}, {"RB", 5}, {"R", 5}, {"LT", 6}, {"ZL", 6}, {"RT", 7}, {"ZR", 7},
        {"Back", 8}, {"Minus", 8}, {"Start", 9}, {"Plus", 9}, {"L Stick", 10}, {"R Stick", 11}, {"Pad Up", 12}, {"Pad Down", 13},
        {"Pad Left", 14}, {"Pad Right", 15}, {"Cross", 0}, {"Circle", 1}, {"Square", 2}, {"Triangle", 3}, {"L1", 4}, {"R1", 5},
        {"L2", 6}, {"R2", 7}, {"Create", 8}, {"Options", 9}, {"L3", 10}, {"R3", 11}};
    for (auto &e : k)
        if (n == e.n) return e.s;
    return -1;
}

// by a help character's glyph (kGlyphOf): the PlayStation's icon of the disc, the sticks' and the D-pad's
int pad_slot_of_glyph(unsigned char ch)
{
    static const char kOrder[] = "ikhjnolmba3wdefgx";       // slots 0..16
    for (int i = 0; kOrder[i]; i++)
        if (kOrder[i] == (char)ch) return i;
    switch (ch) {
    case '2': return 16;
    case 'p': return 17; case 'v': return 18; case 'u': return 19; case 'q': return 20;
    case 'r': return 21; case 't': return 22; case 's': return 23; case 'c': return 24;
    }
    return -1;
}

struct PadIcons { std::vector<u8> rgba; int w = 0, h = 0; };
const PadIcons &pad_icons()
{
    static PadIcons p;
    static bool loaded;
    if (!loaded) {
        loaded = true;
        const uint8_t *d;
        size_t n;
        const char *why = "not in the exe";
        if (!host_resource("PAD_ICONS", d, n) || !png_read::load_bytes(std::vector<u8>(d, d + n), p.rgba, p.w, p.h, why) ||
            p.w != kPadSlots * kPadIcon || p.h != 3 * kPadIcon) {
            fprintf(stderr, "pcplatform: the port's PAD_ICONS: %s\n", why);
            p.rgba.clear();
        }
    }
    return p;
}

// a gamepad button, by its name in pcconfig.cpp
void draw_pad(Cell &c, const Sheet &ft, u32 font, const std::string &name)
{
    g_cell_pad = name;
    static const struct { const char *n; Rgba col; } kFace[] = {
        {"A", {0x30, 0xa0, 0x30, 128}}, {"B", {0xd0, 0x30, 0x30, 128}}, {"X", {0x30, 0x68, 0xd8, 128}}, {"Y", {0xd8, 0xb0, 0x10, 128}}};
    for (auto &f : kFace)
        if (name == f.n) {
            // (a Nintendo pad's four are all of one dark grey, its letters white)
            c.fill([](float x, float y) { return (x - 13) * (x - 13) + (y - 14) * (y - 14) <= 11.5f * 11.5f; }, g_pad_nintendo ? Rgba{0x48, 0x48, 0x4c, 128} : f.col);
            c.text(ft, font, name, 13, 14, 16, 0.9f, WHITE);
            return;
        }
    if (name == "Plus" || name == "Minus") {    // a Nintendo pad's + and -: small round buttons with the sign, drawn (the font may have neither)
        c.fill([](float x, float y) { return (x - 13) * (x - 13) + (y - 14) * (y - 14) <= 9.5f * 9.5f; }, EDGE);
        c.fill([](float x, float y) { return (x - 13) * (x - 13) + (y - 14) * (y - 14) <= 8.5f * 8.5f; }, CAP);
        c.fill([](float x, float y) { return x >= 8.5f && x <= 17.5f && y >= 13.0f && y <= 15.0f; }, WHITE);
        if (name == "Plus") c.fill([](float x, float y) { return x >= 12.0f && x <= 14.0f && y >= 9.5f && y <= 18.5f; }, WHITE);
        return;
    }
    if (name.rfind("Pad ", 0) == 0) {           // the D-pad, with the direction lit
        c.round_rect(9, 3, 17, 25, 2, EDGE);
        c.round_rect(2, 10, 24, 18, 2, EDGE);
        c.round_rect(10, 4, 16, 24, 1, CAP);
        c.round_rect(3, 11, 23, 17, 1, CAP);
        int dir = name == "Pad Up" ? 0 : name == "Pad Down" ? 1 : name == "Pad Left" ? 2 : 3;
        static const float at[4][2] = {{13, 7.5f}, {13, 20.5f}, {6.5f, 14}, {19.5f, 14}};
        arrow(c, dir, at[dir][0], at[dir][1], 3, WHITE);
        return;
    }
    std::string label = name == "L Stick" ? "LS" : name == "R Stick" ? "RS" : name == "Start" ? "Strt" : name;
    c.round_rect(1, 6, 25, 22, 7, EDGE);
    c.round_rect(2, 7, 24, 21, 6, CAP);
    c.text(ft, font, label, 13, 14, 19, 0.75f, WHITE);
}

// A race's objective on the screen (pc_objective_screen), painted for the keyboard: its L2 and R2 are a cop's calls for the
// helicopter and the road block, which the keyboard has on the zone cameras' two keys (pcactions.cpp: events 129 and 128), not on
// the gears' keys that L2 and R2 are while driving. The game's own lines put L2 and R2 there for nothing else.
bool g_objective_keys;

// Whose keys the menus' buttons are painted with (PcDevice::keys): 0 the menus' own (pc_menu_key), 1 and 2 player 1's and player 2's
// half of a keyboard two players share (pc_menu_key_split). Set for a player's own cells, and for the whole font while player 2's
// help is up (pc_paint_buttons, DevScope).
int g_keys_of;
int menu_key_of(int b) { return g_keys_of ? pc_menu_key_split(g_keys_of - 1, b) : pc_menu_key(b); }

// A PS2 button as the device in use has it. In a race the strings name what a button does while
// driving, but what they ask to press to go on (Cross) and pause (Start) are the fixed ones.
void draw_button(Cell &c, const Sheet &ft, u32 font, int b, bool pad, bool driving)
{
    bool fixed = !driving || b == PCB_CROSS || b == PCB_START;
    if (pad) {
        draw_pad(c, ft, font, pc_pad_name(fixed ? pc_menu_pad(b) : g_cfg.pad[b]));
        return;
    }
    if (g_objective_keys && (b == PCB_L2 || b == PCB_R2)) {
        const int *zone = g_cfg.key_zone[b == PCB_L2 ? 0 : 1];
        draw_key(c, ft, font, pc_car_key(zone[0] ? zone[0] : zone[1]));
        return;
    }
    // (in a race: pc_race_key, what the keys press where they are no actions; while driving the same keys are the actions)
    int vk = !driving ? menu_key_of(b) : pc_race_key(b, 0) ? pc_race_key(b, 0) : pc_race_key(b, 1);
    draw_key(c, ft, font, vk);
}

// the disc's icon of a PlayStation button, by its name in pcconfig.cpp: 0 when it has none
unsigned char ps_glyph(const std::string &n)
{
    static const struct { const char *n; char g; } k[] = {
        {"Cross", 'i'}, {"Circle", 'k'}, {"Square", 'h'}, {"Triangle", 'j'}, {"L1", 'n'}, {"R1", 'o'}, {"L2", 'l'}, {"R2", 'm'},
        {"L3", '3'}, {"R3", 'w'}, {"Options", 'a'}, {"Create", 'b'}, {"Pad Up", 'd'}, {"Pad Down", 'e'}, {"Pad Left", 'f'}, {"Pad Right", 'g'}};
    for (auto &e : k)
        if (n == e.n) return (unsigned char)e.g;
    return 0;
}

// 0x90..0x98: the sticks. On the keyboard the left stick is the arrows
void draw_stick(Cell &c, const Sheet &ft, u32 font, bool left, bool pad)
{
    if (pad || !left) {
        draw_pad(c, ft, font, left ? "L Stick" : "R Stick");
        return;
    }
    key_cap(c);
    for (int d = 0; d < 4; d++) {
        static const float at[4][2] = {{13, 8.5f}, {13, 19.5f}, {7.5f, 14}, {18.5f, 14}};
        arrow(c, d, at[d][0], at[d][1], 3, WHITE);
    }
}

}   // namespace

// The cursor of a text being typed: half a second on, half off. The game's fonts are not all whole: the first of these the font has.
std::string pc_text_cursor(u32 font_hash)
{
    if ((GetTickCount64() / 500) & 1) return " ";
    const u32 font = font_hash ? pc_call(FindFont, font_hash) : 0;
    for (unsigned char ch : {'_', '|', '-'})
        if (font && font_glyph(font, ch)) return std::string(1, (char)ch);
    return "-";
}

bool pc_text_cursor_changed()
{
    static uint64_t last;
    const uint64_t now = GetTickCount64() / 500;
    const bool changed = now != last;
    last = now;
    return changed;
}

// ---- the replay's bar --------------------------------------------------------------------
// REPLAYBOTTOM_NEW has the PS2's button under each symbol. Rows 30..60 are a flat band: each button's columns get a copy of the bare column beside
// them and the icon of the same button from BUTTONSOUT, so the bar and the help's text always say the same.
static std::atomic<u32> g_bar_stamp{1};
static struct BarIcon { int w = 0, h = 0, gx = 0, gy = 0; std::vector<u8> rgba; } g_bar_icon[9];     // (gx, gy: its cell on BUTTONSOUT)
static const struct { int x0, x1, button; } kBarKeys[9] = {
    {16, 39, PCB_L1}, {62, 89, PCB_LEFT}, {107, 131, PCB_SQUARE}, {153, 177, PCB_CROSS}, {196, 221, PCB_TRIANGLE},
    {241, 265, PCB_CIRCLE}, {281, 309, PCB_RIGHT}, {325, 354, PCB_SELECT}, {373, 399, PCB_START}};

u32 pc_replay_bar_stamp() { return g_bar_stamp.load(); }

void pc_replay_bar_retouch(u32 *px, int stride)
{
    for (int i = 0; i < 9; i++) {
        const auto &k = kBarKeys[i];
        const BarIcon &ic = g_bar_icon[i];
        for (int y = 29; y <= 60; y++)
            for (int x = k.x0 - 2; x <= k.x1 + 2; x++) px[(size_t)y * stride + x] = px[(size_t)y * stride + k.x0 - 3];
        if (!ic.w) continue;
        const int ox = (k.x0 + k.x1 + 1 - ic.w) / 2, oy = 45 - ic.h / 2;
        for (int y = 0; y < ic.h; y++)
            for (int x = 0; x < ic.w; x++) {
                const u8 *s = &ic.rgba[(size_t)(y * ic.w + x) * 4];
                u32 &d = px[(size_t)(oy + y) * stride + ox + x];
                const int a = s[3] > 128 ? 128 : s[3];
                u32 out = d & 0xff000000;
                for (int c = 0; c < 3; c++) {
                    const int was = (d >> (c * 8)) & 255;
                    out |= (u32)((s[c] * a + was * (128 - a) + 64) / 128) << (c * 8);
                }
                d = out;
            }
    }
}

// The bar four times its size, for the GPU (native_tex.cpp, in place of REPLAYBOTTOM_NEW): the disc's bar with the buttons' columns
// made bare as above, made larger, and each button's icon from the buttons' large sheet (pc_buttons_hires), so the keyboard's
// keys are as sharp there as in the menus and a gamepad's icons follow whatever that sheet has. px: the disc's bar, before
// pc_replay_bar_retouch. False while there is no large sheet.
bool pc_replay_bar_hires(const u32 *px, int stride, int w, int h, std::vector<u32> &out, int &ow, int &oh)
{
    if (g_btn_hi.empty() || w <= 0 || h <= 0) return false;
    std::vector<u32> bare((size_t)w * h);
    for (int y = 0; y < h; y++) memcpy(&bare[(size_t)y * w], px + (size_t)y * stride, (size_t)w * 4);
    for (int i = 0; i < 9; i++) {
        const auto &k = kBarKeys[i];
        for (int y = 29; y <= 60 && y < h; y++)
            for (int x = k.x0 - 2; x <= k.x1 + 2; x++) bare[(size_t)y * w + x] = bare[(size_t)y * w + k.x0 - 3];
    }
    const int K = 4;
    ow = w * K, oh = h * K;
    out.assign((size_t)ow * oh, 0);
    auto texel = [&](int x, int y, float c[4]) {
        x = (std::min)((std::max)(x, 0), w - 1), y = (std::min)((std::max)(y, 0), h - 1);
        const u32 v = bare[(size_t)y * w + x];
        const float a = (float)(v >> 24);
        c[0] = (v & 255) * a, c[1] = (v >> 8 & 255) * a, c[2] = (v >> 16 & 255) * a, c[3] = a;
    };
    auto b8 = [](float v) { return (u32)std::lround(std::fmin(std::fmax(v, 0.0f), 255.0f)); };
    for (int Y = 0; Y < oh; Y++)
        for (int X = 0; X < ow; X++) {
            const float fx = (X + 0.5f) / K - 0.5f, fy = (Y + 0.5f) / K - 0.5f;
            const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
            const float ax = fx - x0, ay = fy - y0;
            float c00[4], c10[4], c01[4], c11[4], c[4];
            texel(x0, y0, c00), texel(x0 + 1, y0, c10), texel(x0, y0 + 1, c01), texel(x0 + 1, y0 + 1, c11);
            for (int q = 0; q < 4; q++) c[q] = (c00[q] * (1 - ax) + c10[q] * ax) * (1 - ay) + (c01[q] * (1 - ax) + c11[q] * ax) * ay;
            out[(size_t)Y * ow + X] = c[3] > 0.01f ? b8(c[0] / c[3]) | b8(c[1] / c[3]) << 8 | b8(c[2] / c[3]) << 16 | (u32)std::lround(c[3]) << 24 : 0;
        }
    // The bar's top line, its symbols: the user's upscale of his choosing (2026-12-08, "yes, embed it"), REPLAY_TOP in speed.rc,
    // rows 0..24 of the bar's columns 0..399 four times their size (work/nshots/replaytop/make.py, from his 2816x352 picture fitted
    // at 7.04 and no offset), in the disc's grey and each symbol's middle over its key's middle (he chose it from a preview, the
    // symbols move by up to 6.75 texels). Only over a bar whose symbols are the game's by looks (a mod's own keeps the smooth one
    // above): the disc's light texels and the picture's (each 4 x 4's mean), each widened by 7 texels either way for the moves, are
    // to cover each other (the game's: 82 %; the game's moved 20 texels along: 46 %, 6 rows down: 36 %).
    // (A drawing of them anew in shapes and a sharp-edged upscale of the disc's pixels were both turned down on 2026-12-02.)
    {
        static std::vector<u32> top;
        static int tw, th;
        static bool loaded;
        if (!loaded) {
            loaded = true;
            const uint8_t *p;
            size_t n;
            std::vector<u8> rgba;
            const char *why = "not in the exe";
            if (host_resource("REPLAY_TOP", p, n) && png_read::load_bytes(std::vector<u8>(p, p + n), rgba, tw, th, why) && tw == 1600 && th == 100) {
                top.resize((size_t)tw * th);
                memcpy(top.data(), rgba.data(), top.size() * 4);
            } else {
                fprintf(stderr, "pcplatform: the port's REPLAY_TOP: %s\n", why);
            }
        }
        const int rows = th / K, cols = tw / K;
        if (!top.empty() && w >= cols && h > rows && ow >= tw) {
            const int R = 7;
            std::vector<u8> disc((size_t)rows * cols), mine((size_t)rows * cols);
            for (int y = 0; y < rows; y++)
                for (int x = 0; x < cols; x++) {
                    int sum = 0;
                    for (int j = 0; j < K; j++)
                        for (int i = 0; i < K; i++) sum += top[(size_t)(y * K + j) * tw + x * K + i] & 255;
                    if ((px[(size_t)y * stride + x] & 255) > 90)
                        for (int d = (std::max)(x - R, 0); d <= (std::min)(x + R, cols - 1); d++) disc[(size_t)y * cols + d] = 1;
                    if (sum / (K * K) > 64)
                        for (int d = (std::max)(x - R, 0); d <= (std::min)(x + R, cols - 1); d++) mine[(size_t)y * cols + d] = 1;
                }
            int both = 0, either = 0;
            for (size_t i = 0; i < disc.size(); i++) both += disc[i] && mine[i], either += disc[i] || mine[i];
            const bool same = either && both * 100 >= either * 70;
            static int told;
            if (told++ < 2)
                fprintf(stderr, "pcplatform: the port's REPLAY_TOP over the disc's bar: %d %% the same: %s\n", either ? both * 100 / either : 0,
                        same ? "taken" : "the disc's is another, left as it is");
            if (same)
                for (int y = 0; y < th; y++)
                    for (int x = 0; x < tw; x++) {
                        u32 &d = out[(size_t)y * ow + x];
                        d = (d & 0xff000000) | (top[(size_t)y * tw + x] & 0xffffff);
                    }
        }
    }
    // each icon over it as pc_replay_bar_retouch puts it, from the large sheet
    for (int i = 0; i < 9; i++) {
        const auto &k = kBarKeys[i];
        const BarIcon &ic = g_bar_icon[i];
        if (!ic.w) continue;
        const int ox = (k.x0 + k.x1 + 1 - ic.w) / 2, oy = 45 - ic.h / 2;
        for (int y = 0; y < ic.h * K; y++)
            for (int x = 0; x < ic.w * K; x++) {
                const int SX = ic.gx * K + x, SY = ic.gy * K + y, DX = ox * K + x, DY = oy * K + y;
                if (SX >= g_btn_hw || SY >= g_btn_hh || DX < 0 || DY < 0 || DX >= ow || DY >= oh) continue;
                const u32 sv = g_btn_hi[(size_t)SY * g_btn_hw + SX];
                u32 &d = out[(size_t)DY * ow + DX];
                const int a = (int)(sv >> 24) > 128 ? 128 : (int)(sv >> 24);
                u32 o = d & 0xff000000;
                for (int ch = 0; ch < 3; ch++) {
                    const int was = (d >> (ch * 8)) & 255, sc = (sv >> (ch * 8)) & 255;
                    o |= (u32)((sc * a + was * (128 - a) + 64) / 128) << (ch * 8);
                }
                d = o;
            }
    }
    return true;
}

// The layouts' screen's hints have cells of their own in the buttons' font (below): 1 the three spare ones of the sticks', 0
// Select's and L3's, where this font has no glyphs in the spare ones (the hints then stand as they stood before 2026-11-25,
// and a layout of the player's own shows those two buttons as the hints); -1 not known yet (the font is not there).
static int g_hint_cells = -1;
int pc_layout_hint_cells() { return g_hint_cells; }

// A player's device for what is painted while it stands (pcconfig.h, PcDevice): the gamepad's kind as pc_pad_name and draw_pad read
// it, and whose keys (g_keys_of); none: as it was
struct DevScope {
    const PcDevice *d;
    int ps, nin, keys;
    explicit DevScope(const PcDevice *dev) : d(dev), ps(g_pad_playstation), nin(g_pad_nintendo), keys(g_keys_of)
    {
        if (!d) return;
        g_pad_playstation = d->pad && d->kind == 1;
        g_pad_nintendo = d->pad && d->kind == 2;
        g_keys_of = d->keys;
    }
    ~DevScope()
    {
        if (d) g_pad_playstation = ps, g_pad_nintendo = nin, g_keys_of = keys;
    }
};

// the keys, the device or the context changed: the sheet again
void pc_paint_buttons()
{
    static PcConfig last;
    static int last_state = -1;
    // the game's controller layouts (Joystick Config, b6657464) show what each button does in a race: the race's keys and buttons
    const bool layouts = pc_screen_hash() == 0xb6657464;
    // That screen is the gamepad's: it shows a gamepad's buttons whatever is in use, PlayStation's unless an Xbox pad is there or chosen.
    // Its hints (Back and Help at the bottom, and "press ... to edit" under a layout of the player's own) are the device's in use, as
    // on every screen: they have cells of their own there, since Triangle's, Circle's and Cross's are the layout's. The cells are
    // three of the sticks' that no layout of a gamepad shows ('p', 'v', 'u': the help characters 0x90, 0x91, 0x93). They were
    // Select's and L3's until 2026-11-25; a layout of the player's own can give those two buttons a thing, and shows them.
    // The help opened by player 2 (pcmenu.cpp, pc_help_player): the whole font is player 2's device while it is up, its lines then
    // showing that player's buttons (the user, 2026-12-11: "Help for player 2 shows player 1's keys"). The two players' car select
    // (pcmenu.cpp, add_carsel2p_hints): each half's Next and Back in four cells of their own, the left stick's ('p', 'v' player
    // 1's, 'u', 'q' player 2's: the glyphs 16, 17, 19, 20), each painted with its player's device.
    const bool c2p = !layouts && pc_carsel2p_hints();
    const int helper = layouts ? 0 : pc_help_player();
    const PcDevice dev[2] = {pc_player_device(0), pc_player_device(1)};
    const DevScope help_scope(helper == 1 ? &dev[1] : nullptr);
    const bool hand = helper == 1 ? dev[1].pad : window_input_kind() == 1;
    // a race's objective, with the keyboard in use: its lines are about driving, so the keys are the driving ones (the boost's
    // Shift was a "-" there, the menus having no key for R3; the user, 2026-11-26)
    const bool objective = !hand && !layouts && pc_objective_screen();
    g_objective_keys = objective;
    bool pad = hand || layouts, driving = (pc_racing() && !pc_race_menu()) || layouts || objective;
#ifdef HP2_DEBUGCAM
    bool pc_photo_on();                     // photomode.cpp, a trial build's: its hints are the menus' buttons
    const bool photo = pc_photo_on();
    if (photo) driving = false;
#else
    const bool photo = false;
#endif
    bool ps = layouts ? g_layout_playstation != 0 : pad && g_pad_playstation;
    // (and once FONT_A's large sheet's layout is in force: the keys' names are drawn from it then, pcmenu.cpp fonts_remade_apply)
    float glyph_game[5];
    const u32 font_a = pc_call(FindFont, pc_hash("FONT_A")), glyph_a = font_a ? font_glyph(font_a, 'A') : 0;
    const bool big_letters_on = glyph_a && pc_glyph_game(glyph_a, glyph_game);
    int state = (pad ? 1 : 0) | (driving ? 2 : 0) | (ps ? 4 : 0) | (layouts ? 8 : 0) | (hand ? 16 : 0) | (g_pad_nintendo ? 32 : 0) | (objective ? 64 : 0) |
                (big_letters_on ? 128 : 0) | (photo ? 256 : 0) | (c2p ? 512 : 0) | (helper ? 1024 : 0) | (g_keys_of << 11) | (pc_debugcam_switched() ? 8192 : 0);
    for (int p = 0; p < 2; p++)
        if (c2p) state |= ((dev[p].pad ? 1 : 0) | dev[p].kind << 1 | dev[p].keys << 3) << (14 + p * 5);
    if (state == last_state && !memcmp(last.key, g_cfg.key, sizeof last.key) && !memcmp(last.pad, g_cfg.pad, sizeof last.pad) &&
        !memcmp(last.key_zone, g_cfg.key_zone, sizeof last.key_zone))
        return;
    u32 buttons = pc_call(FindFont, pc_hash("BUTTONSOUT")), letters = pc_call(FindFont, pc_hash("FONT_A"));
    Sheet out, ft;
    if (!out.load(buttons) || !ft.load(letters)) return;
    const bool spare = font_glyph(buttons, 'p') && font_glyph(buttons, 'v') && font_glyph(buttons, 'u');
    g_hint_cells = spare ? 1 : 0;
    last_state = state;
    memcpy(last.key, g_cfg.key, sizeof last.key);
    memcpy(last.pad, g_cfg.pad, sizeof last.pad);
    memcpy(last.key_zone, g_cfg.key_zone, sizeof last.key_zone);

    // what the disc has, before the first paint: a PlayStation pad gets its own icons from it
    static std::vector<u8> disc_px;
    static u8 disc_pal[64];
    if (disc_px.empty()) {
        const int h = 256;                  // BUTTONSOUT is 128 x 256
        disc_px.resize((size_t)out.w * h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < out.w; x++) disc_px[(size_t)y * out.w + x] = (u8)out.get(x, y);
        memcpy(disc_pal, host(out.palette), 64);
    }
    // (build 49, the user: «в игре есть механизм постоянной подгрузки иконок ... оптимизируй») The sheet is painted again at each
    // change of the device in use, and on the phone that is the finger and the buttons back and forth: the large sheet (512 x 1024)
    // worked out texel by texel each time, then the replay bar made from it, both built and uploaded again (replay hitches of
    // 170-420 ms in the S23's log of 2026-12-17). A paint is the same for the same state and keys (the test above): the last 8 are
    // kept, and one of them is put back as it was, the small sheet's bytes, its palette, the large sheet, the bar's icons and the
    // number of that paint (pc_replay_bar_stamp: the textures then find their own pictures of it kept, native_tex.cpp).
    struct Painted {
        std::vector<u8> small;
        u8 pal[64];
        std::vector<u32> hi;
        int hw = 0, hh = 0, hint = 0;
        BarIcon icons[9];
        u32 stamp = 0;
        uint64_t used = 0;
    };
    static std::map<std::string, Painted> painted;
    static uint64_t paints;
    static u32 next_stamp = 1;
    static unsigned kept_paints;
    const auto paint_t0 = std::chrono::steady_clock::now();
    std::string pkey((const char *)&state, sizeof state);
    pkey.append((const char *)g_cfg.key, sizeof g_cfg.key);
    pkey.append((const char *)g_cfg.pad, sizeof g_cfg.pad);
    pkey.append((const char *)g_cfg.key_zone, sizeof g_cfg.key_zone);
    pkey.append((const char *)&out.w, sizeof out.w);
    const size_t small_bytes = (size_t)out.w * 256 / 2;     // (BUTTONSOUT: 128 x 256 at 4 bits)
    // too small as an icon in the title's line: the word, of the same length
    const auto press_text = [&] {
        if (g_press_text && !pc_racing()) {     // the title's text: gone once the race has been loaded
            // a copy: for a word with no translation tr gives back its own argument, here a temporary that is gone after this line
            const std::string s = tr(pad ? "PRESS START" : "PRESS ENTER");
            memcpy(host(g_press_text), s.c_str(), std::min<size_t>(s.size() + 1, 63));
            SB(g_press_text + 63, 0);
            pc_call(UpdateAllText);
        }
    };
    {
        auto hit = painted.find(pkey);
        if (hit != painted.end() && hit->second.small.size() == small_bytes) {
            Painted &e = hit->second;
            memcpy(host(out.pixels), e.small.data(), small_bytes);
            memcpy(host(out.palette), e.pal, 64);
            g_btn_hi = e.hi;
            g_btn_hw = e.hw, g_btn_hh = e.hh;
            for (int i = 0; i < 9; i++) g_bar_icon[i] = e.icons[i];
            g_hint_cells = e.hint;
            e.used = ++paints;
            g_bar_stamp = e.stamp;
            press_text();
            kept_paints++;
            return;
        }
    }

    static const int kBtn[16] = {PCB_START, PCB_SELECT, PCB_UP, PCB_DOWN, PCB_LEFT, PCB_RIGHT, PCB_CROSS, PCB_TRIANGLE,
                                 PCB_SQUARE, PCB_CIRCLE, PCB_L1, PCB_R1, PCB_L2, PCB_R2, -1, PCB_R3};
    struct KeyCell { int gx, gy, gw, gh; std::function<void(Cell &)> draw; };
    std::vector<KeyCell> keys;          // the keyboard's cells, drawn again at four times the size below
    struct IconCell { int gx, gy, gw, gh, slot, row = -1; };      // row: the pictures' row of the cell's own device, -1 the sheet's
    std::vector<IconCell> icons;        // the gamepads' cells, their pictures from PAD_ICONS below
    bool from_disc[30] = {};            // cells made larger from the disc's own picture (the wheel's and the pedals')
    for (int i = 0; i < 30; i++) {
        unsigned char ch = (unsigned char)kGlyphOf[i];
        u32 g = ch == 0x92 ? 0 : font_glyph(buttons, ch);
        if (!g) continue;
        int gx = (int)glyph_f(g, 4), gy = (int)glyph_f(g, 8), gw = (int)glyph_f(g, 12), gh = (int)glyph_f(g, 16);
        // the two players' car select: a player's Next (Cross) or Back (Triangle), by that player's device
        if (c2p && (i == 16 || i == 17 || i == 19 || i == 20)) {
            const PcDevice *d = &dev[i >= 19 ? 1 : 0];
            const int b = i == 16 || i == 19 ? PCB_CROSS : PCB_TRIANGLE;
            auto draw = [&, d, b](Cell &cc) {
                const DevScope own(d);
                if (d->pad) draw_pad(cc, ft, letters, pc_pad_name(pc_menu_pad(b)));
                else draw_key(cc, ft, letters, menu_key_of(b));
            };
            Cell cell(gw, gh);
            g_cell_key = false;
            g_cell_pad.clear();
            draw(cell);
            cell.store(out, gx, gy, ps ? disc_pal : nullptr);
            if (g_cell_key) keys.push_back({gx, gy, gw, gh, draw});
            else if (pad_slot_of_name(g_cell_pad) >= 0)
                icons.push_back({gx, gy, gw, gh, pad_slot_of_name(g_cell_pad), d->kind == 1 ? 1 : d->kind == 2 ? 2 : 0});
            continue;
        }
        // Back, Help and "edit" on the layouts' screen: the menu's button of each, in a cell of its own
        const int hint = !layouts ? -1 : spare ? (i == 16 ? PCB_TRIANGLE : i == 17 ? PCB_CIRCLE : i == 19 ? PCB_SQUARE : -1)
                                               : (i == 1 ? PCB_TRIANGLE : i == 14 ? PCB_CIRCLE : -1);
        if (hint >= 0) {
            const int menu = hint;
            if (hand && ps) {
                const unsigned char want = ps_glyph(pc_pad_name(pc_menu_pad(menu)));
                u32 src = font_glyph(buttons, want);
                int sx = src ? (int)glyph_f(src, 4) : gx, sy = src ? (int)glyph_f(src, 8) : gy;
                for (int y = 0; y < gh; y++)
                    for (int x = 0; x < gw; x++) out.set(gx + x, gy + y, disc_px[(size_t)(sy + y) * out.w + sx + x]);
                if (src && pad_slot_of_glyph(want) >= 0) icons.push_back({gx, gy, gw, gh, pad_slot_of_glyph(want)});
            } else {
                auto draw = [&, i, menu](Cell &cc) {
                    if (i == 19 && !hand) draw_key(cc, ft, letters, 0x2E);       // "edit" on the keyboard: the Delete key (window_delete_pressed)
                    else draw_button(cc, ft, letters, menu, hand, false);
                };
                Cell cell(gw, gh);
                g_cell_key = false;
                g_cell_pad.clear();
                draw(cell);
                cell.store(out, gx, gy, ps ? disc_pal : nullptr);        // a key's cap among the disc's icons: in their colours
                if (g_cell_key) keys.push_back({gx, gy, gw, gh, draw});
                else if (pad_slot_of_name(g_cell_pad) >= 0) icons.push_back({gx, gy, gw, gh, pad_slot_of_name(g_cell_pad)});
            }
            continue;
        }
        if (ps) {
            // the button bound, in the icon of its help character; the sticks and the rest as they are
            unsigned char from = ch;
            if (i < 16 && kBtn[i] >= 0) {
                int b = kBtn[i];
                bool fixed = !driving || b == PCB_CROSS || b == PCB_START;
                if (unsigned char want = ps_glyph(pc_pad_name(fixed ? pc_menu_pad(b) : g_cfg.pad[b]))) from = want;
            }
            u32 src = font_glyph(buttons, from);
            int sx = src ? (int)glyph_f(src, 4) : gx, sy = src ? (int)glyph_f(src, 8) : gy;
            for (int y = 0; y < gh; y++)
                for (int x = 0; x < gw; x++) out.set(gx + x, gy + y, disc_px[(size_t)(sy + y) * out.w + sx + x]);
            if (src && pad_slot_of_glyph(from) >= 0) icons.push_back({gx, gy, gw, gh, pad_slot_of_glyph(from)});
            continue;
        }
        if (i >= 25) {
            // The D-pad alone ('x', '2'): the gamepad's picture of it. The wheel and the pedals ('y', 'z', '1'): the disc's own, which
            // the port has no picture for; they were painted empty here before (the user, 2026-12-11: "fix it"). In the small sheet in
            // its 16 colours, in the large one from the disc's colours (from_disc below).
            if (i <= 26) {
                icons.push_back({gx, gy, gw, gh, 16});
                continue;
            }
            Cell cell(gw, gh);
            for (int y = 0; y < gh; y++)
                for (int x = 0; x < gw; x++) {
                    const u8 *e = &disc_pal[disc_px[(size_t)(gy + y) * out.w + gx + x] * 4];
                    cell.px[(size_t)(y * gw + x)] = Rgba{(float)e[0], (float)e[1], (float)e[2], (float)e[3]};
                }
            cell.store(out, gx, gy);
            from_disc[i] = true;
            continue;
        }
        auto draw = [&, i](Cell &cc) {
            if (i == 14 && layouts && spare) draw_pad(cc, ft, letters, "L Stick");     // the left stick's press, on the layouts' screen
            else if (i == 14) draw_key(cc, ft, letters, 0x2E);  // the font's L3, which no other screen shows: the Delete key, for the profiles' hint
            else if (i < 16 && kBtn[i] >= 0) draw_button(cc, ft, letters, kBtn[i], pad, driving);
            else if (i >= 16 && i < 21) draw_stick(cc, ft, letters, true, pad);
            else if (i >= 21 && i < 25) draw_stick(cc, ft, letters, false, pad);
        };
        Cell cell(gw, gh);
        g_cell_key = false;
        g_cell_pad.clear();
        draw(cell);
        cell.store(out, gx, gy);
        if (g_cell_key) keys.push_back({gx, gy, gw, gh, draw});
        else if (i >= 16 && i < 25 && !g_cell_pad.empty()) icons.push_back({gx, gy, gw, gh, pad_slot_of_glyph(ch)});     // a stick's way
        else if (pad_slot_of_name(g_cell_pad) >= 0) icons.push_back({gx, gy, gw, gh, pad_slot_of_name(g_cell_pad)});
    }
    for (int i = 0; i < 16; i++)
        for (int k = 0; k < 4; k++) SB(out.palette + (u32)i * 4 + (u32)k, ps ? disc_pal[i * 4 + k] : kPal[i][k]);
    // the large sheet: each glyph's cell of the small one made larger (by its own texels only, as the GPU took them), then the
    // keyboard's cells drawn anew at that size
    {
        const int K = 4, sw = out.w, shh = 256;
        g_btn_hw = sw * K, g_btn_hh = shh * K;
        g_btn_hi.assign((size_t)g_btn_hw * g_btn_hh, 0);
        for (int n = 0; n < 30; n++) {
            const u32 g = kGlyphOf[n] == '\x92' ? 0 : font_glyph(buttons, (unsigned char)kGlyphOf[n]);
            if (!g) continue;
            const int gx = (int)glyph_f(g, 4), gy = (int)glyph_f(g, 8), gw = (int)glyph_f(g, 12), gh = (int)glyph_f(g, 16);
            auto texel = [&](int x, int y, float c[4]) {
                x = (std::min)((std::max)(x, 0), gw - 1), y = (std::min)((std::max)(y, 0), gh - 1);
                if (from_disc[n]) {
                    const u8 *e = &disc_pal[disc_px[(size_t)(gy + y) * out.w + gx + x] * 4];
                    const float a = e[3];
                    c[0] = e[0] * a, c[1] = e[1] * a, c[2] = e[2] * a, c[3] = a;
                    return;
                }
                const u32 e = out.palette + (u32)out.get(gx + x, gy + y) * 4;
                const float a = LB(e + 3);
                c[0] = LB(e) * a, c[1] = LB(e + 1) * a, c[2] = LB(e + 2) * a, c[3] = a;       // (premultiplied)
            };
            for (int Y = 0; Y < gh * K; Y++)
                for (int X = 0; X < gw * K; X++) {
                    const float fx = (X + 0.5f) / K - 0.5f, fy = (Y + 0.5f) / K - 0.5f;
                    const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
                    const float ax = fx - x0, ay = fy - y0;
                    float c00[4], c10[4], c01[4], c11[4], c[4];
                    texel(x0, y0, c00), texel(x0 + 1, y0, c10), texel(x0, y0 + 1, c01), texel(x0 + 1, y0 + 1, c11);
                    for (int q = 0; q < 4; q++) c[q] = (c00[q] * (1 - ax) + c10[q] * ax) * (1 - ay) + (c01[q] * (1 - ax) + c11[q] * ax) * ay;
                    const float a = c[3];
                    auto b8 = [](float v) { return (u32)std::lround(std::fmin(std::fmax(v, 0.0f), 255.0f)); };
                    const u32 v = a > 0.01f ? b8(c[0] / a) | b8(c[1] / a) << 8 | b8(c[2] / a) << 16 | (u32)std::lround(std::fmin(a, 128.0f)) << 24 : 0;
                    g_btn_hi[(size_t)(gy * K + Y) * g_btn_hw + gx * K + X] = v;
                }
        }
        for (const KeyCell &kc : keys) {
            Cell big(kc.gw, kc.gh, K);
            kc.draw(big);
            big.store_hi(kc.gx, kc.gy);
        }
        // the gamepads' cells: their pictures, square in the middle of the cell (by the nearest texel when the cell is another size)
        const PadIcons &pi = pad_icons();
        const int sheet_row = ps ? 1 : g_pad_nintendo ? 2 : 0;
        for (const IconCell &ic : icons) {
            if (pi.rgba.empty() || ic.slot < 0 || ic.slot >= kPadSlots) continue;
            const int row = ic.row >= 0 ? ic.row : sheet_row;
            const int cw = ic.gw * K, chh = ic.gh * K, side = (std::min)(cw, chh), ox = (cw - side) / 2, oy = (chh - side) / 2;
            Cell lo(ic.gw, ic.gh);
            for (int Y = 0; Y < chh; Y++)
                for (int X = 0; X < cw; X++) {
                    u32 v = 0;
                    const int x = X - ox, y = Y - oy;
                    if (x >= 0 && y >= 0 && x < side && y < side) {
                        const int sx = ic.slot * kPadIcon + x * kPadIcon / side, sy = row * kPadIcon + y * kPadIcon / side;
                        const u8 *p = &pi.rgba[((size_t)sy * pi.w + sx) * 4];
                        const u32 a = (p[3] * 128u + 127) / 255;
                        if (a) v = p[0] | p[1] << 8 | p[2] << 16 | a << 24;
                        // the small sheet's texel: the mean of its K x K (premultiplied)
                        Rgba &s = lo.px[(size_t)(Y / K) * ic.gw + X / K];
                        const float w = p[3] / 255.0f / (K * K);
                        s.r += p[0] * w, s.g += p[1] * w, s.b += p[2] * w, s.a += w * 128;
                    }
                    g_btn_hi[(size_t)(ic.gy * K + Y) * g_btn_hw + ic.gx * K + X] = v;
                }
            for (Rgba &s : lo.px)
                if (s.a > 0) s.r /= s.a / 128, s.g /= s.a / 128, s.b /= s.a / 128;
            lo.store(out, ic.gx, ic.gy, ps ? disc_pal : nullptr);
        }
    }
    for (int i = 0; i < 9; i++) {
        BarIcon &ic = g_bar_icon[i];
        ic.w = 0;
        for (int n = 0; n < 16; n++)
            if (kBtn[n] == kBarKeys[i].button)
                if (u32 g = font_glyph(buttons, (unsigned char)kGlyphOf[n])) {
                    const int gx = (int)glyph_f(g, 4), gy = (int)glyph_f(g, 8);
                    ic.gx = gx, ic.gy = gy;
                    ic.w = (int)glyph_f(g, 12);
                    ic.h = (int)glyph_f(g, 16);
                    ic.rgba.resize((size_t)ic.w * ic.h * 4);
                    for (int y = 0; y < ic.h; y++)
                        for (int x = 0; x < ic.w; x++)
                            memcpy(&ic.rgba[(size_t)(y * ic.w + x) * 4], ps ? &disc_pal[out.get(gx + x, gy + y) * 4] : kPal[out.get(gx + x, gy + y)], 4);
                }
    }
    {   // (build 49) kept (above): a number of its own, never one of an earlier paint's
        if (painted.size() >= 8) {
            auto least = painted.begin();
            for (auto it = painted.begin(); it != painted.end(); ++it)
                if (it->second.used < least->second.used) least = it;
            painted.erase(least);
        }
        Painted &e = painted[pkey];
        const u8 *sp = (const u8 *)host(out.pixels);
        e.small.assign(sp, sp + small_bytes);
        memcpy(e.pal, host(out.palette), 64);
        e.hi = g_btn_hi;
        e.hw = g_btn_hw, e.hh = g_btn_hh;
        for (int i = 0; i < 9; i++) e.icons[i] = g_bar_icon[i];
        e.hint = g_hint_cells;
        e.stamp = ++next_stamp;
        e.used = ++paints;
        g_bar_stamp = e.stamp;
    }
    press_text();
    static int told;
    if (told++ < 30)
        fprintf(stderr, "pcplatform: the buttons' sheet painted in %.1f ms (build 49; paints put back as kept so far: %u)\n",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - paint_t0).count(), kept_paints);
}

// ---- TEMP diagnostics (HP2_DIAG=1): the attract demo's idle timer and the speech library's own messages ----------------------------
extern FILE *g_hle_log;
static bool diag_on()
{
    static const bool on = getenv("HP2_DIAG") != nullptr;
    return on;
}

// ConsiderStartDemoMode(Timer &last_active_time): the demo starts when (RealTimer - last) * k > BeginDemoModeTimeout
void HOOK_ConsiderStartDemoMode__FR5Timer(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on()) {
        const u32 gp = c.r[28].w[0], timer = c.r[4].w[0];
        static u32 calls, last_value;
        const u32 now = LW(gp - 19608), last = LW(timer);
        float k, timeout;
        u32 kw = LW(gp - 30500), tw = LW(gp - 23100);
        memcpy(&k, &kw, 4);
        memcpy(&timeout, &tw, 4);
        if (last != last_value || ++calls % 120 == 0) {
            fprintf(g_hle_log, "demo: timer %08x now %u last %u%s idle %.2f s of %.2f, attract mgr %08x replay state %u %u\n", timer, now, last,
                    last != last_value ? " (reset)" : "", (float)(s32)(now - last) * k, timeout, LW(0x2f0000 - 32), LW(0x2f0000 + 2400 + 4),
                    LW(0x2f0000 + 2400 + 8));
            fflush(g_hle_log);
            last_value = last;
        }
    }
    orig(c);
}

void HOOK_StartDemoMode__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on()) fprintf(g_hle_log, "demo: StartDemoMode\n"), fflush(g_hle_log);
    orig(c);
    if (diag_on()) fprintf(g_hle_log, "demo: StartDemoMode returned\n"), fflush(g_hle_log);
}

static void spch_string(const char *what, u32 s)
{
    char buf[300];
    int i = 0;
    for (; i < 299 && s; i++) {
        char ch = (char)LB(s + (u32)i);
        if (!ch) break;
        buf[i] = ch == '\n' ? ' ' : ch;
    }
    buf[i] = 0;
    fprintf(g_hle_log, "spch: %s %s\n", what, buf);
    fflush(g_hle_log);
}

void HOOK_S_AbortMessage__9cSEDWedgePce(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on()) spch_string("abort", c.r[4].w[0]);
    orig(c);
}

void HOOK_SPCHLOG_SaveMessage(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on()) spch_string("message", c.r[4].w[0]);
    police_log_library(c.r[4].w[0]);
    orig(c);
}

void HOOK_ChangeGameFlow__F13GameFlowStateT0(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on()) fprintf(g_hle_log, "flow: ChangeGameFlow %u %u (ra %08x)\n", c.r[4].w[0], c.r[5].w[0], c.r[31].w[0]), fflush(g_hle_log);
    // After an attract demo the front end opens by how it ended (0x2fc1d0, RCStateReplayDemoModeCallback and RCStateAIDemoModeCallback
    // write it, LaunchFrontendMenus reads it): 2, a button or the recording left, straight to the main menu; 1, played out, the title
    // screen and its films again, the PS2's loop, which on a PC looks like the game starting over. Here a demo that played out goes back
    // to the main menu it was started from, as one that was stopped does. 7 is the race being left for the front end.
    if (c.r[4].w[0] == 7 && LW(0x2fc1d0) == 1) SW(0x2fc1d0, 2);
    if (c.r[4].w[0] == 4 || c.r[4].w[0] == 5 || c.r[4].w[0] == 7) police_log_race_over();
    // 4 and 5, a track starting to load (from the front end, or a race restarted): what still sounds of the old race or the menus
    // is stopped, as the PS2's seconds of loading let it ring out (issue 58: the voices assert on a restart)
    if (c.r[4].w[0] == 4 || c.r[4].w[0] == 5) sound_voices_silence_unkept();
    orig(c);
}

void HOOK_SetEndReason__15DemoDiscManager17DemoDiscEndReason(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on()) fprintf(g_hle_log, "demo: SetEndReason %u (ra %08x)\n", c.r[5].w[0], c.r[31].w[0]), fflush(g_hle_log);
    orig(c);
}

void HOOK_RCStateNoneCallback__15RaceCoordinator9RCMessagei(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on() && c.r[5].w[0] != 3) fprintf(g_hle_log, "rc: None msg %u param %u (ra %08x)\n", c.r[5].w[0], c.r[6].w[0], c.r[31].w[0]), fflush(g_hle_log);
    orig(c);
}

void HOOK_RCStateAIDemoModeCallback__15RaceCoordinator9RCMessagei(Ctx &c, void (*orig)(Ctx &))
{
    if (diag_on() && c.r[5].w[0] != 3) fprintf(g_hle_log, "rc: AIDemo msg %u param %u (ra %08x)\n", c.r[5].w[0], c.r[6].w[0], c.r[31].w[0]), fflush(g_hle_log);
    orig(c);
}

// HP2_REPLAYKEEPON=1: a replay that has left its recording plays on, as the port had it before its floats were the EE's (for looking at
// where the world goes once it differs). Without it the game does what it does on a PS2: it skips the rest (VerifyDebugChecksums).
static bool replay_keeps_on()
{
    static const bool on = getenv("HP2_REPLAYKEEPON") != nullptr;
    return on;
}

static u32 g_replay_steps, g_replay_diffs;
static bool g_replay_left_told;             // this replay's leaving its recording is in the log

// RC_SKIP_REPLAY from VerifyDebugChecksums (see there). An attract demo that leaves its recording is ended, as on a PS2: the next one
// starts. A replay of the player's own race is another matter: the game closes it on the spot and the player, who asked to see the race,
// is back in it with no word (and what the port knows to have made such replays differ is mended: the racers' turns, the road blocks'
// gaps). So one of the player's that still differs plays on, as the port had it before its floats were the EE's, and the log says so.
void HOOK_PostMessage__15RaceCoordinator9RCMessagei(Ctx &c, void (*orig)(Ctx &))
{
    extern bool g_in_verify;
    const u32 rc = LW(c.r[28].w[0] - 22216);
    const bool skip = c.r[5].w[0] == 11 && g_in_verify, demo = rc && LW(rc) == 9;     // RCSTATE_REPLAY_DEMO_MODE
    if (diag_on() && !skip) fprintf(g_hle_log, "rc: PostMessage %u %u (ra %08x)\n", c.r[5].w[0], c.r[6].w[0], c.r[31].w[0]), fflush(g_hle_log);
    if (skip && (replay_keeps_on() || !demo)) {
        if (!g_replay_left_told) {
            g_replay_left_told = true;
            fprintf(g_hle_log, "replay: left its recording at step %u (the world's timer %u); it plays on\n", g_replay_steps + 1, LW(c.r[28].w[0] - 0x4c78));
            fflush(g_hle_log);
        }
        return;
    }
    orig(c);
}

ULONG64 g_replay_cycles_at;
void HOOK_ChangeState__15RaceCoordinator7RCState(Ctx &c, void (*orig)(Ctx &))
{
    u32 to = c.r[5].w[0];
    if (!lan_flow(c.r[4].w[0], to)) return;                            // (a race on the LAN has no replay, and goes on for the others)
    if (to != c.r[5].w[0]) c.r[5].d[0] = (u64)(s64)(s32)to;
    const u32 state = c.r[5].w[0];
    // TEMP (HP2_DIAG): the game thread's cycles over a replay, the measure of its work that the clock's speed and the waits do not change
    ULONG64 &cycles_at = g_replay_cycles_at;
    static u32 rc_state = 0;
    if (diag_on() && (rc_state == 9 || rc_state == 4 || rc_state == 5) && state != rc_state) {
        ULONG64 now = 0;
        QueryThreadCycleTime(GetCurrentThread(), &now);
        fprintf(g_hle_log, "replay: done, %u steps, %.1f million cycles of the game's thread, %.3f million a step\n", g_replay_steps,
                (now - cycles_at) / 1e6, g_replay_steps ? (now - cycles_at) / 1e6 / g_replay_steps : 0.0);
        // HP2_DEMOQUIT: a checking run ends with its replay, not by the clock (work/nshots/t5/demos5.sh)
        static const bool quit = getenv("HP2_DEMOQUIT") != nullptr;
        if (quit) {
            fprintf(g_hle_log, "replay: %u steps in all, %u differ\n", g_replay_steps, g_replay_diffs);
            fflush(g_hle_log), fflush(stderr);
            TerminateProcess(GetCurrentProcess(), 0);
        }
    }
    if (state == 4 || state == 5 || state == 9) {
        g_replay_steps = g_replay_diffs = 0;                // a replay starts
        g_replay_left_told = false;
        // HP2_QUIETCORE=<logical processor, an even one>: for measuring on a machine that does other work. The game's thread stays
        // on that processor above the others' priority, and a thread of ours that only pauses holds the processor's other half
        // (the next one), so nobody else's work shares the core; what a pausing neighbour costs is the same in every run.
        static const char *quiet = getenv("HP2_QUIETCORE");
        static bool quiet_set;
#ifdef _WIN32
        if (quiet && !quiet_set) {
            quiet_set = true;
            const int cpu = atoi(quiet) & ~1;
            SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
            SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            CloseHandle(CreateThread(nullptr, 0, [](LPVOID p) -> DWORD {
                SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << (int)(intptr_t)p);
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
                for (;;) YieldProcessor();
            }, (LPVOID)(intptr_t)(cpu + 1), 0, nullptr));
            fprintf(g_hle_log, "replay: the game's thread on processor %d, its other half held\n", cpu);
        }
#endif
        QueryThreadCycleTime(GetCurrentThread(), &cycles_at);
    }
    rc_state = state;
    if (diag_on()) fprintf(g_hle_log, "rc: ChangeState %u (ra %08x)\n", c.r[5].w[0], c.r[31].w[0]), fflush(g_hle_log);
    orig(c);
}

// ---- replays: the world's checksum -------------------------------------------------------------------------------------------------
// A replay (the attract demo's REPLAY\ files, the instant and auto replays) stores, each world step, a byte of a checksum of the world:
// WorldTimer and each car's (x + y) * 65536 (World::CalculateDebugChecksum). VerifyDebugChecksums compares it while replaying and on any
// difference posts RC_SKIP_REPLAY: the game does not show a replay that has left its recording, it goes on to the next. The port used to
// drop that message, when its floats were not the EE's to the last bit and every replay differed at its first step. They are now
// (eefloat.h), and a replay that differs is left to the game, as on a PS2: of the five attract recordings one does, T43GreenM5 at its
// step 2745, with every float operation checked against the model (-DEE_CHECK). HP2_REPLAYKEEPON=1 plays on regardless.
// Each replay's steps are counted, and the first that differs goes to the log: how far the PC's world keeps to the PS2's (HP2_DIAG).
void leak_step(u32 gp, bool capturing, bool playing, u32 replay_step);     // HP2_REPLAYLEAKS (after the heap's hooks below)
bool g_in_verify;
static u32 g_recorded = ~0u;                // TEMP: the recording's byte VerifyDebugChecksums has just read (HP2_CHKLOG)

void HOOK_GetData__13ReplayManagerii(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    if (g_in_verify) g_recorded = c.r[2].w[0] & 0xff;
}

// TEMP: HP2_WATCH=<timer>,<hex address>: from the replay step of that timer on, every write to that word of the game's memory and the
// code that made it (a debug register of the game's thread; the place as an offset into speed.exe, for speed.map)
static u32 g_watch_addr, g_watch_timer;
#ifdef _WIN32
static LONG CALLBACK watch_hit(EXCEPTION_POINTERS *e)
{
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6 & 1)) return EXCEPTION_CONTINUE_SEARCH;
    static int n;
    if (n++ < 600)
        fprintf(stderr, "watch: %08x = %08x at +%llx after the step of timer %u\n", g_watch_addr, LW(g_watch_addr),
                (unsigned long long)(e->ContextRecord->Rip - (DWORD64)GetModuleHandleW(nullptr)), g_watch_timer);
    e->ContextRecord->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void watch_step(u32 timer)
{
    static const char *const want = getenv("HP2_WATCH");
    static bool armed;
    g_watch_timer = timer;
    if (!want || armed || (u32)strtoul(want, nullptr, 10) != timer) return;
    const char *comma = strchr(want, ',');
    if (!comma) return;
    armed = true;
    g_watch_addr = (u32)strtoul(comma + 1, nullptr, 16);
    AddVectoredExceptionHandler(1, watch_hit);
    HANDLE me = nullptr;                            // a thread's registers are set from another, while it is stopped
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &me, 0, FALSE, DUPLICATE_SAME_ACCESS);
    HANDLE helper = CreateThread(nullptr, 0, [](void *h) -> DWORD {
        SuspendThread((HANDLE)h);
        CONTEXT cx = {};
        cx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        cx.Dr0 = (DWORD64)host(g_watch_addr);
        cx.Dr7 = 1 | (1 << 16) | (3 << 18);         // the first register, on a write, four bytes
        const BOOL ok = SetThreadContext((HANDLE)h, &cx);
        ResumeThread((HANDLE)h);
        return ok;
    }, me, 0, nullptr);
    WaitForSingleObject(helper, INFINITE);
    CloseHandle(helper), CloseHandle(me);
    fprintf(stderr, "watch: armed on %08x at timer %u\n", g_watch_addr, timer);
}
#else
static void watch_step(u32 timer) { g_watch_timer = timer; }     // (a debug register of the thread: Windows only)
#endif

void HOOK_VerifyDebugChecksums__5World(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], rm = LW(gp - 22440);      // pReplayManager: +0 playing, +4 recording
    const u32 flag = rm ? LW(rm + 12) : 0;
    const bool playing = rm && LW(rm) && !LW(rm + 4);
    const u32 world = c.r[4].w[0];
    g_in_verify = true;
    orig(c);
    g_in_verify = false;
    if (rm) leak_step(gp, LW(rm + 4) != 0, playing, g_replay_steps + 1);
    if (!playing) return;
    g_replay_steps++;
    watch_step(LW(gp - 0x4c78));
    // TEMP: HP2_MEMPATCH=<timer>,<file>: the file's pairs of words, an address and what to put there, after the step of that timer
    static const char *const mp = getenv("HP2_MEMPATCH");
    if (mp)
        if ((u32)strtoul(mp, nullptr, 10) == LW(gp - 0x4c78) && strchr(mp, ','))
            if (FILE *f = fopen(strchr(mp, ',') + 1, "rb")) {
                u32 pair[2], n = 0;
                while (fread(pair, 4, 2, f) == 2) SW(pair[0], pair[1]), n++;
                fclose(f);
                fprintf(stderr, "mempatch: %u words\n", n);
            }
    // TEMP: HP2_POKE=<timer>,<hex address>=<hex word>[,<address>=<word>...]: words put into the game's memory after the step of that timer
    static const char *const poke = getenv("HP2_POKE");
    if (poke)
        if ((u32)strtoul(poke, nullptr, 10) == LW(gp - 0x4c78))
            for (const char *p = strchr(poke, ','); p; p = strchr(p + 1, ',')) {
                char *eq = nullptr;
                const u32 a = (u32)strtoul(p + 1, &eq, 16);
                if (eq && *eq == '=') {
                    fprintf(stderr, "poke: %08x was %08x", a, LW(a));
                    SW(a, (u32)strtoul(eq + 1, nullptr, 16));
                    fprintf(stderr, ", now %08x\n", LW(a));
                }
            }
    // TEMP: HP2_MEMDUMP=<prefix> with HP2_MEMDUMPT=<timer>[,<timer>...]: the game's whole memory as the step of that timer leaves it
    static const char *const pre = getenv("HP2_MEMDUMP"), *const list = getenv("HP2_MEMDUMPT");
    if (pre) {
        char want[16], name[400];
        snprintf(want, sizeof want, "%u", LW(gp - 0x4c78));
        if (list && strstr(list, want)) {
            snprintf(name, sizeof name, "%s_%s.bin", pre, want);
            if (FILE *f = fopen(name, "wb")) fwrite(g_ram, 1, 0x02000000, f), fclose(f);
        }
    }
    // TEMP: HP2_CHKLOG=<file>, the parts of the checksum each step of a replay: the timer, each car's (x + y) * 65536 as the sum takes it
    // (World +0x1c cars at +0x2c; a car's place at +0x60), the word the object at World +0x18 adds (+0x380), and whether the step matched
    static FILE *chk = getenv("HP2_CHKLOG") ? fopen(getenv("HP2_CHKLOG"), "w") : nullptr;
    if (chk) {
        const u32 n = LW(world + 0x1c), extra = LW(world + 0x18);
        fprintf(chk, "%u t %u %s rec %02x cars %u extra %08x:%08x seed %08x |", g_replay_steps, LW(gp - 0x4c78), LW(rm + 12) != flag ? "DIFF" : "ok",
                g_recorded, n, extra, extra ? LW(extra + 0x380) : 0, LW(world + 0x178));
        for (u32 i = 0; i < n && i < 40; i++) {
            const u32 car = LW(world + 0x2c + i * 4);
            float x, y, z;
            const u32 wx = LW(car + 0x60), wy = LW(car + 0x64), wz = LW(car + 0x68);
            memcpy(&x, &wx, 4), memcpy(&y, &wy, 4), memcpy(&z, &wz, 4);
            fprintf(chk, " %08x(%.3f %.3f %.3f)[%08x %08x]", car, x, y, z, wx, wy);
        }
        fprintf(chk, "\n");
        if (extra && g_replay_steps >= 2738 && g_replay_steps <= 2752) {      // the object's own words about the one that is summed
            fprintf(chk, "  obj");
            for (u32 a = 0x2c0; a < 0x3c0; a += 4) fprintf(chk, " %03x:%08x", a, LW(extra + a));
            fprintf(chk, "\n");
        }
        if (g_replay_steps % 64 == 0) fflush(chk);
        static const u32 quit_at = getenv("HP2_REPLAYQUIT") ? (u32)strtoul(getenv("HP2_REPLAYQUIT"), nullptr, 10) : 0;   // TEMP: the run ends there
        if (quit_at && LW(gp - 0x4c78) == quit_at) fflush(chk), fflush(stderr), TerminateProcess(GetCurrentProcess(), 0);
    }
    if (g_replay_steps == 1500 && diag_on()) {             // TEMP: the work of a replay's first 1500 steps, in the game thread's cycles
        extern ULONG64 g_replay_cycles_at;
        ULONG64 now = 0;
        QueryThreadCycleTime(GetCurrentThread(), &now);
        fprintf(g_hle_log, "replay: 1500 steps took %.1f million cycles of the game's thread\n", (now - g_replay_cycles_at) / 1e6);
        fflush(g_hle_log);
    }
    static ULONGLONG began;                                // when the replay's first step was
    if (g_replay_steps == 1) began = GetTickCount64();
    if (LW(rm + 12) != flag) {                             // a difference: the game set this and posted the skip
        // +0xc is retail's own word, not the A1.56 PausedFlag (that is +0x10): "this race's replay has left its recording". Only the
        // constructor clears it, and while it is set the pause menu greys Replay out for the rest of the race and the race's highlights
        // stop at once (BeginNextRaceHighlight). On a PS2 the replay was closed by the skip as well; the port lets the player's own
        // replay play on (HOOK_PostMessage above), so it takes the word back too: Replay stays in the menu and can be watched again.
        const u32 rc = LW(gp - 22216);
        if (replay_keeps_on() || !(rc && LW(rc) == 9)) SW(rm + 12, flag);     // not RCSTATE_REPLAY_DEMO_MODE
        if (!g_replay_diffs++ && diag_on())
            fprintf(g_hle_log, "replay: first difference at step %u (world loop %u, timer %u), %.2f s after its first step\n", g_replay_steps,
                    LW(gp - 19552), LW(gp - 19576), (GetTickCount64() - began) / 1000.0),
                fflush(g_hle_log);
    }
    if (g_replay_steps % 300 == 0 && diag_on())
        fprintf(g_hle_log, "replay: %u steps, %u differ%s\n", g_replay_steps, g_replay_diffs, g_replay_diffs ? "" : " (in step with the recording)"),
            fflush(g_hle_log);
}


// TEMP (HP2_DIAG): where a frame's CPU goes in a replay: GetTimestep (which waits for real time while a replay plays) and the world's step
static double g_t_gettimestep, g_t_dotimestep;
static u32 g_t_steps;
static double now_ms()
{
#ifdef _WIN32
    static LARGE_INTEGER f;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
// ServiceResourceLoading (0x199788): a step of the game's loading. Each call lets the queue of files read one piece (128 KB at the
// most, ServiceQueuedFiles) and turns one file that has come whole into what it is (LoadResourceIfFileTransferFinished); it returns
// whether nothing is left (gp-19944, the files still wanted, is 0). The main loop calls it once a frame, which paced the loading to
// a PS2's drive: a piece a frame, 4 to 8 MB a second. The disk here reads a piece in microseconds, so the step is repeated while
// files are wanted, for up to 8 ms of a frame: the loading's screen keeps its frames, the loading takes what the work takes. The
// order of the reads and of the files' callbacks is the game's own. HP2_PS2LOADING=1: a step a frame, as it was.
void HOOK_ServiceResourceLoading__Fv(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    static const bool paced = getenv("HP2_PS2LOADING") != nullptr;
    if (paced) return;
    // Busy: resource files still wanted (gp-19944), or reads of the file layer on their way (its list of AsyncEntry at gp-14696 is
    // not empty: the list's head points at itself when it is). A read is a state machine made for a drive (AsyncRealCDRead,
    // 0x256130): the step that sends it says "in progress", and the step that finds it done comes with the next service, a frame
    // later on the PS2. Here the read is done when it is sent, so the next service can follow at once. It has to be a service from
    // here, the main loop: finishing the read inside the call that starts it hung the game (bReadAsync's callers, the films' and the
    // music's ring buffer among them, count on the callback coming after they have returned).
    const u32 gp = c.r[28].w[0], list = gp - 14696;
    auto busy = [&] { return LW(gp - 19944) != 0 || LW(list) != list; };
    if (!busy()) return;
    // A race on the LAN waits here for all of it, 3 s at the most: a car is put where another player has it, and the track is to be there then
    const bool all = lan_race_runs();
    const double until = now_ms() + (all ? 3000.0 : 8.0);
    for (int idle = 0; all || idle < 3;) {
        const u32 head = LW(list), state = head != list ? LW(head + 12) : 0, left = head != list ? LW(head + 24) : 0, wanted = LW(gp - 19944);
        orig(c);
        if (!busy() || now_ms() >= until) break;
        const u32 head2 = LW(list);
        const bool moved = head2 != head || LW(gp - 19944) != wanted || (head2 != list && (LW(head2 + 12) != state || LW(head2 + 24) != left));
        idle = moved ? 0 : idle + 1;
        if (all && !moved) Sleep(1);
    }
}

// QueuedFile::BeginRead (0x1ad760): the next piece of a queued file, min(the piece's size at +72, what is left of the file), read
// straight into the file's own buffer (+8) at its place. The piece is 1 MB as the constructor has it and 128 KB as the loaders set
// it (ChangeQueuedFileParams): the pace of a PS2's drive, nothing the data needs. Here the piece is the whole file: one read a file.
// HP2_PS2LOADING=1: the game's pieces.
void HOOK_BeginRead__10QueuedFile(Ctx &c, void (*orig)(Ctx &))
{
    static const bool paced = getenv("HP2_PS2LOADING") != nullptr;
    if (!paced) SW(c.r[4].w[0] + 72, 0x7fffffff);
    orig(c);
}

static bool g_in_gettimestep;
void HOOK_GetTimestep__5World(Ctx &c, void (*orig)(Ctx &))
{
    const double t0 = now_ms();
    Phase timed(PH_WAIT_TICK);
    g_in_gettimestep = true;
    orig(c);
    g_in_gettimestep = false;
    g_t_gettimestep += now_ms() - t0;
}
// HP2_REPLAYNOWAIT: a replay does not wait for real time (GetTimestep spins on the ticker until its step is due): the demo as fast as it goes,
// its steps the same, for timing and profiles
void HOOK_bGetTickerDifference__FUiUi(Ctx &c, void (*orig)(Ctx &))
{
    static const bool nowait = getenv("HP2_REPLAYNOWAIT") != nullptr;
    orig(c);
    if (nowait && g_in_gettimestep) c.f[0].f = 1e9f;
    // The game spins here, a core kept busy, till the step is due: GetTimestep's loop is while (difference * $f22 < $f20), both registers
    // its own and still set in this call. While more than 2.5 ms are left the thread sleeps a millisecond (the timer's resolution is 1 ms,
    // sound_driver.cpp, iop_kernel.cpp), and the loop asks again; the end of the wait is the game's own spin, as exact as before. HP2_SPINWAIT=1: as it was.
    static const bool spin = getenv("HP2_SPINWAIT") != nullptr;
    if (g_in_gettimestep && !spin && !nowait) {
        const float left = c.f[20].f - c.f[0].f * c.f[22].f;
        if (left > 0.0025f && left < 1.0f) Sleep(1);
    }
}
#ifdef EE_COUNT
uint64_t g_ee_count[8];
// where the divisions and multiplications outside the world's step are made: return addresses, the most frequent to the log
static bool g_in_step;
static struct Site { void *at; uint64_t n; } g_sites[2][65536];
__attribute__((noinline)) void ee_count_site(int kind)
{
    if (g_in_step) return;
    void *ra = __builtin_return_address(0);
    Site &e = g_sites[kind][((uintptr_t)ra * 0x9E3779B97F4A7C15ull) >> 48];
    if (e.at != ra) e.at = ra, e.n = 0;
    e.n++;
}
static void ee_sites_log()
{
    for (int kind = 0; kind < 2; kind++)
        for (int k = 0; k < 12; k++) {
            Site *best = nullptr;
            for (Site &e : g_sites[kind])
                if (e.n && (!best || e.n > best->n)) best = &e;
            if (!best) break;
            fprintf(g_hle_log, "site: %s at image + %llx: %llu\n", kind ? "mul" : "div", (unsigned long long)((uintptr_t)best->at - (uintptr_t)GetModuleHandleA(nullptr)), (unsigned long long)best->n);
            best->n = 0;
        }
    memset(g_sites, 0, sizeof g_sites);
}
#endif
void HOOK_DoTimestep__5Worldf(Ctx &c, void (*orig)(Ctx &))
{
    const double t0 = now_ms();
    Phase timed(PH_WORLD_REST);
#ifdef EE_COUNT
    uint64_t at_entry[8];
    memcpy(at_entry, g_ee_count, sizeof at_entry);
    g_in_step = true;
#endif
    lan_step_before(c);
    orig(c);
    lan_step_after(c);
    g_t_dotimestep += now_ms() - t0;
#ifdef EE_COUNT
    g_in_step = false;
    if ((g_t_steps + 1) % 900 == 0) ee_sites_log();
    {
        static uint64_t in_step[8], before[8];
        for (int i = 0; i < 8; i++) in_step[i] += g_ee_count[i] - at_entry[i];
        if ((g_t_steps + 1) % 300 == 0) {
            fprintf(g_hle_log, "count: a step: add %.0f mul %.0f div %.0f sqrt %.0f add4 %.0f mul4 %.0f recurrences %.0f; outside the step, a step: add %.0f mul %.0f div %.0f sqrt %.0f add4 %.0f mul4 %.0f\n",
                    in_step[0] / 300.0, in_step[1] / 300.0, in_step[2] / 300.0, in_step[3] / 300.0, in_step[4] / 300.0, in_step[5] / 300.0, in_step[6] / 300.0,
                    (g_ee_count[0] - before[0] - in_step[0]) / 300.0, (g_ee_count[1] - before[1] - in_step[1]) / 300.0, (g_ee_count[2] - before[2] - in_step[2]) / 300.0,
                    (g_ee_count[3] - before[3] - in_step[3]) / 300.0, (g_ee_count[4] - before[4] - in_step[4]) / 300.0, (g_ee_count[5] - before[5] - in_step[5]) / 300.0);
            for (int i = 0; i < 8; i++) before[i] = g_ee_count[i], in_step[i] = 0;
        }
    }
#endif
    if (++g_t_steps % 300 == 0 && diag_on()) {
        fprintf(g_hle_log, "timing: %u steps: GetTimestep %.2f ms a step, DoTimestep %.2f ms a step\n", g_t_steps, g_t_gettimestep / 300, g_t_dotimestep / 300);
        fflush(g_hle_log);
        g_t_gettimestep = g_t_dotimestep = 0;
    }
}

// TEMP: HP2_DEMOWHOLE=1, the attract demo does not jump from scene to scene: the scene it starts with has no end (the snapshot's +0x34,
// which ServiceDemoMode waits for), so the recording plays on through what lies between the scenes. For telling a world that has left
// its recording from a scene that does not start as the recording was.
void HOOK_AdvanceSnapshot__14DemoModeReplayb(Ctx &c, void (*orig)(Ctx &))
{
    static const bool whole = getenv("HP2_DEMOWHOLE") != nullptr;
    const u32 self = c.r[4].w[0];
    orig(c);
    if (!whole) return;
    if (const u32 snap = LW(self + 0x20)) {
        fprintf(stderr, "demo: scene %u, snapshot %08x: times %u..%u, end %u, now endless\n", LW(self + 0x1c), snap, LW(snap + 0x28), LW(snap + 0x2c), LW(snap + 0x34));
        SW(snap + 0x34, 0x7fffffff);
    }
}

// What a recording's snapshot leaves out. A scene of an attract demo starts from a snapshot in the recording, and the game's snapshots do
// not hold everything. A road block (tCopManager, gp-15620: +316 of them from +320, 120 bytes each) comes back with its place (+68) but
// without its gap (+92, the point AIActionAvoidRoadBlock, 0x1c98e0, steers its car through): CalculateRoadBlockParameters (0x226478) made
// that with the world's random numbers when the block was called, the snapshot does not carry it and nothing makes it again, so the car
// steers by what fresh memory holds (MemoryPool's 0xaa), leaves the recording, and VerifyDebugChecksums ends the demo. That is the green
// BMW's demo (JUL23\T43GreenM5, the fourth), three steps into its second scene, and by the game's own code the PS2's too. The gap below
// is the recording's own: what that road block holds when the recording is played through without the jump (HP2_DEMOWHOLE), with which
// every step of the scene matches the recorded checksums. HP2_NOREPLAYFIX=1 leaves the recording as it is.
struct ReplayFix {
    u32 demo, timer;            // which recording (DemoModeReplay +12), and the world's timer the snapshot brings
    float cx, cy;               // the road block, by its place
    u32 gap_x, gap_y;           // its gap, as the words of the two floats
};
static const ReplayFix kReplayFixes[] = {{4, 1328074, -211.068f, 2533.61f, 0xc35c400bu, 0x451efe57u}};

// The same for a race played here. The game takes a snapshot by writing it and reading it back at once (TakeSnapshot, 0x13e9f0, calls
// RestoreSnapshot), so that the race goes on from what a replay will start from; and the road blocks come out of that without their gaps
// too, in the race itself. Their gaps are noted before a snapshot is taken and put back after it, and kept by the world's timer: a replay
// that starts from that snapshot gets the same ones. HP2_NOREPLAYFIX=1: none of it.
struct BlockGap {
    u32 cx, cy, gap_x, gap_y;   // the block's place and its gap, as the floats' words
};
struct SnapshotGaps {
    u32 timer;
    std::vector<BlockGap> blocks;
    std::array<u32, 8> steps;   // the PS2's steps the race had made, and the clock's part in the one begun (steps60.cpp)
    u32 sim_seed;               // the world's own draws from the shared random numbers (HOOK_bRandom below)
};
static std::vector<SnapshotGaps> g_snapshot_gaps;       // the last 4096 snapshots (two a second in a race)
std::array<u32, 8> steps60_state();
void steps60_restore(const std::array<u32, 8> &s);
static bool g_taking_snapshot;
void leak_image_take(u32 gp);     // HP2_REPLAYLEAKS (after the heap's hooks below)
void leak_check(u32 gp);

static std::vector<BlockGap> road_block_gaps(u32 gp)
{
    std::vector<BlockGap> out;
    const u32 cops = LW(gp - 15620);
    if (!cops) return out;
    const u32 n = LW(cops + 316);
    for (u32 i = 0; i < n && i < 64; i++) {
        const u32 block = cops + 320 + i * 120;
        out.push_back({LW(block + 68), LW(block + 72), LW(block + 92), LW(block + 96)});
    }
    return out;
}

static u32 road_block_gaps_back(u32 gp, const std::vector<BlockGap> &gaps)
{
    const u32 cops = LW(gp - 15620);
    if (!cops) return 0;
    const u32 n = LW(cops + 316);
    u32 put = 0;
    for (u32 i = 0; i < n && i < 64; i++) {
        const u32 block = cops + 320 + i * 120;
        for (const BlockGap &g : gaps)
            if (g.cx == LW(block + 68) && g.cy == LW(block + 72)) {
                if (LW(block + 92) != g.gap_x || LW(block + 96) != g.gap_y) put++;
                SW(block + 92, g.gap_x);
                SW(block + 96, g.gap_y);
                break;
            }
    }
    return put;
}

// The game's shared random numbers (bRandom(int) and bRandom(float), the seed at gp-14472) are in no snapshot of a replay, and the
// cameras, the rain's splashes (each drawn picture), the cops' speech, the drivers' animations, the menus and the jukebox draw from
// them as well as three parts of the world: a car's lurch off a brake stand (PhysicsCar::Move), the AI's brake stand on the grid
// (AICarController::Think) and the call for a supervisor in a pursuit (tCopManager::PossibleCallSupervisor). A replay recomputes
// the world from a snapshot with other cameras and other pictures, so those three got other numbers than in the race and the cars
// went apart, the game's 8-bit checksum noticing it later. Those three draw here from a seed of their own, kept with each snapshot
// (SnapshotGaps) and put back with it; the rest go on drawing from the shared one. The developers' demos (RC state 9) as they were.
static u32 g_sim_seed;
static bool g_sim_seed_set;     // taken from the shared seed at the first snapshot; before it the world draws from the shared one

static bool sim_random_caller(u32 ra)
{
    return (ra - 0x137d90u < 3944u)         // Move__10PhysicsCarf
        || (ra - 0x191148u < 2536u)         // Think__15AICarControllerf
        || (ra - 0x2253e8u < 252u);         // PossibleCallSupervisor__11tCopManagerP8tPursuit
}

static void sim_random(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NOREPLAYFIX") != nullptr;
    const u32 gp = c.r[28].w[0], rc = LW(gp - 22216);
    if (off || !g_sim_seed_set || !sim_random_caller(c.r[31].w[0]) || (rc && LW(rc) == 9)) {
        orig(c);
        return;
    }
    const u32 at = gp - 14472, shared = LW(at);
    SW(at, g_sim_seed);
    orig(c);
    g_sim_seed = LW(at);
    SW(at, shared);
}

void HOOK_bRandom__Fi(Ctx &c, void (*orig)(Ctx &)) { sim_random(c, orig); }
void HOOK_bRandom__Ff(Ctx &c, void (*orig)(Ctx &)) { sim_random(c, orig); }

void HOOK_TakeSnapshot__13ReplayManagerPCc(Ctx &c, void (*orig)(Ctx &))
{
    static const bool off = getenv("HP2_NOREPLAYFIX") != nullptr;
    const u32 gp = c.r[28].w[0];
    if (off) {
        orig(c);
        return;
    }
    if (!g_sim_seed_set) g_sim_seed = LW(gp - 14472), g_sim_seed_set = true;
    const std::vector<BlockGap> gaps = road_block_gaps(gp);
    const std::array<u32, 8> steps = steps60_state();
    const bool was = g_taking_snapshot;
    g_taking_snapshot = true;
    orig(c);
    g_taking_snapshot = was;
    const u32 put = road_block_gaps_back(gp, gaps);
    const u32 timer = LW(gp - 0x4c78);
    // While the player's own replay plays, the game takes its passing snapshots again at the race's times: the race's record of that
    // time stays (the replay's state is what is checked against it, not the truth). The developers' demos record as before.
    const u32 rm = LW(gp - 22440), rc = LW(gp - 22216);
    const bool own_replay = rm && LW(rm) && !(rc && LW(rc) == 9);
    bool have = false;
    if (own_replay)
        for (const SnapshotGaps &s : g_snapshot_gaps) have |= s.timer == timer;
    if (!have) {
        for (auto it = g_snapshot_gaps.begin(); it != g_snapshot_gaps.end();)
            it = it->timer == timer ? g_snapshot_gaps.erase(it) : it + 1;
        if (g_snapshot_gaps.size() >= 4096) g_snapshot_gaps.erase(g_snapshot_gaps.begin());
        g_snapshot_gaps.push_back({timer, gaps, steps, g_sim_seed});
    }
    leak_image_take(gp);
    if (diag_on()) fprintf(g_hle_log, "replay: snapshot taken at timer %u with %zu road blocks, %u gaps put back\n", timer, gaps.size(), put), fflush(g_hle_log);
}

// The sixth recording of the attract demos, the red Corvette on the Outback (JUL23\T22RedCorvette), which the disc has and the game's list
// leaves out. A snapshot keeps the pieces of road and wall that cars and things were touching by their numbers in the track's table, and
// after the recording was made that table lost one piece, somewhere between 5947 and 16023: every wall behind it is one number lower now.
// So each touched wall came back as its neighbour some metres away, more pairs were tested for touching than were recorded, the world's
// random numbers went apart in the second step and the car, steered by the recording, stood at a wall after 24 s. Of the eight walls in
// the recording's scenes each has its recorded point of touch on the wall before it, to 0.2 mm; the 27 pieces of road have it on their own.
static bool g_restoring_recording;

void HOOK___25TrackPolygonCollisionBodyiP19TopologyTreePolygon(Ctx &c, void (*orig)(Ctx &))
{
    if (g_restoring_recording) {
        const u32 race = 0x31a898, table = LW(0x2f9498 + 16);       // TheRaceParameters; TheTopologyTree.pPolygonTable, 32 bytes a piece
        const u32 number = (c.r[6].w[0] - table) / 32;
        if (LW(race) == 22 && LW(race + 28) && number > 16000) {    // TrackNumber, ReplayDemoMode
            if (diag_on()) fprintf(g_hle_log, "replay: wall %u of the recording is %u now\n", number, number - 1), fflush(g_hle_log);
            c.r[6].d[0] = c.r[6].w[0] - 32;
        }
    }
    orig(c);
}

void HOOK_RestoreSnapshot__13ReplayManagerP14ReplaySnapshot(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0];
    g_restoring_recording = !g_taking_snapshot && !getenv("HP2_NOREPLAYFIX");
    orig(c);
    g_restoring_recording = false;
    if (!g_taking_snapshot) lan_world_put_back(c);
    struct AtEnd {      // after the port's own fixes below, whichever way the hook leaves
        u32 gp;
        ~AtEnd() { if (!g_taking_snapshot) leak_check(gp); }
    } at_end{gp};
    static const bool off = getenv("HP2_NOREPLAYFIX") != nullptr;
    const u32 demo = LW(0x2f0960 + 12), timer = LW(gp - 0x4c78), cops = LW(gp - 15620);
    if (diag_on() && !g_taking_snapshot) fprintf(g_hle_log, "replay: snapshot restored, demo %u, timer %u\n", demo, timer), fflush(g_hle_log);
    if (off) return;
    if (!g_taking_snapshot)                 // a replay starts from a snapshot of this race: the gaps its road blocks had
        for (const SnapshotGaps &s : g_snapshot_gaps)
            if (s.timer == timer) {
                steps60_restore(s.steps);
                g_sim_seed = s.sim_seed;
                const u32 put = road_block_gaps_back(gp, s.blocks);
                if (diag_on()) fprintf(g_hle_log, "replay: %zu road blocks of that snapshot, %u gaps put back\n", s.blocks.size(), put), fflush(g_hle_log);
            }
    if (!cops) return;
    for (const ReplayFix &f : kReplayFixes) {
        if (f.demo != demo || f.timer != timer) continue;
        const u32 n = LW(cops + 316);
        for (u32 i = 0; i < n && i < 64; i++) {
            const u32 block = cops + 320 + i * 120, wx = LW(block + 68), wy = LW(block + 72);
            float x, y;
            memcpy(&x, &wx, 4), memcpy(&y, &wy, 4);
            if (std::fabs(x - f.cx) > 0.01f || std::fabs(y - f.cy) > 0.01f) continue;
            if (diag_on())
                fprintf(g_hle_log, "replay: road block %u gets its gap, %08x %08x for %08x %08x\n", i, f.gap_x, f.gap_y, LW(block + 92), LW(block + 96)),
                    fflush(g_hle_log);
            SW(block + 92, f.gap_x);
            SW(block + 96, f.gap_y);
        }
    }
}

// The attract demos in the menus: which one is next. The game's list (DemoModeReplayFilenames) has five, a random one first and then in
// turn; the port's has the disc's sixth recording too, the red Corvette's (above), after the fifth or as the first. ConsiderLaunching
// counts to five itself, so the sixth goes through the list's slot 0, a developer's own recording that no disc has: DemoModeReplay +36, the
// number a tweaker asks for, names it for this call, and +12, the demo that is on, says 6 after it, from which the game goes on to 1.
// TEMP: HP2_DEMOREPLAY=<1..6>, that recording each time.
void HOOK_ConsiderLaunching__14DemoModeReplay(Ctx &c, void (*orig)(Ctx &))
{
    static const int which = getenv("HP2_DEMOREPLAY") ? atoi(getenv("HP2_DEMOREPLAY")) : -1;
    const u32 demos = c.r[4].w[0], asked = LW(demos + 36), last = LW(demos + 12);
    if (which >= 1 && which <= 5) SW(demos + 36, (u32)which);
    const bool sixth = which >= 0 ? which == 6 : (s32)asked < 0 && (last == 5 || (last == 0 && GetTickCount64() % 6 == 0));
    if (!sixth) {
        orig(c);
        return;
    }
    static u32 name;
    if (!name) {
        static const char kName[] = "JUL23\\T22RedCorvette.bin";
        g_pc_ctx = &c;
        name = pc_keep(sizeof kName);
        memcpy(host(name), kName, sizeof kName);
        SW(0x2f0948, name);             // DemoModeReplayFilenames[0]
    }
    SW(demos + 36, 0);
    orig(c);
    SW(demos + 36, asked);
    SW(demos + 12, 6);
}

// ---- what the game's heap holds, by name: for the guard below, and HP2_HEAPLOG=<file> ----------------
// The heap is the PS2's: one MemoryPool from the program's end to the stack, under 29 MB. A block's header (8 bytes before what bMalloc
// returns: flags, padding, the mark 0x2222, the block's bytes) has no name, but nearly every allocation is asked for with one
// (bMalloc(size, name, line, flags), which goes on to bMalloc(size, flags)). The live blocks are kept here by that name, or by the
// caller's return address where there is none: under a thousand of them, and a race takes and gives back less than one a frame. With
// HP2_HEAPLOG the file gets the sum by name every 900 frames: bytes, blocks, the largest.
#include <algorithm>
#include <map>
#include <vector>
#include <unordered_map>
namespace {
struct HeapBlock {
    std::string name;
    u32 bytes;
    u64 header = 0;                         // as bMalloc wrote it
    bool told = false;                      // the guard has said that it is spoiled
};
const char *const g_heap_log = getenv("HP2_HEAPLOG");
std::unordered_map<u32, HeapBlock> g_heap_live;
std::string g_heap_name;
u64 g_heap_allocs, g_heap_frees;
u32 g_heap_peak;

// The game's thread changes the list, and a thread that has seen the game crash or hang may want to read it then.
std::atomic<bool> g_heap_list_busy;
class HeapList {
public:
    explicit HeapList(int tries = 0)        // 0: until it is free
    {
        for (int n = 0; !(mine_ = !g_heap_list_busy.exchange(true)) && (!tries || n < tries); n++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ~HeapList() { if (mine_) g_heap_list_busy = false; }
    explicit operator bool() const { return mine_; }

private:
    bool mine_ = false;
};
}   // namespace


// ---- the heap's second part, past 32 MB (2026-12-15, the user: "the game's heap up to 128 MB") ------------------------------------
// The game's heap is MemoryPools[0] (gp-14496): bWare's list of free blocks over the PS2's memory from the program's end to the stack,
// 28.7 MB. A mod with more in it (the longer tracks of a data mod) leaves it little, and a request it has no block for ends the game
// (bMalloc says "Out of memory" and gives 0). So 100 MB more past 32 MB (ps2.h kExtHeapOff), taken only when the PS2's part has no
// block for the request: a game that fits is laid out to the byte as before (the demos, the replays' snapshots). The second part is the
// port's own list (first fit, neighbours joined) with the game's block header (pool, front padding, 0x2222, size) and its 0xaa fill;
// bFree and bResizeMalloc of a block there come here, and bCountFreeMemory / bLargestMalloc count it too (the game asks for its replay
// buffer by the free memory, MarkTheBeginningOfTime and DoEndSnapshot). Things there are read and written as any memory below
// 0x10000000 (ps2.h host), and the page watch (memwatch.h) covers them too.
// That is for the whole game, from 2026-12-25 on without asking (hp2.ini's memory_128, 1). With 0 the part is there all the same, for
// what the port adds itself and asks to lie there (HeapFar, pcheap.h: the bodies' copies of the dents on every car), and the free
// memory the game counts stays the PS2's.
namespace {
const u32 kXHeapLo = EXT_BASE + kExtHeapOff, kXHeapHi = kXHeapLo + kExtHeapBytes;
std::map<u32, u32> g_xheap_free;            // start -> bytes
u32 g_xheap_used, g_xheap_most, g_xheap_told;
u32 g_main_heap;                            // bytes of the PS2's part, seen before the first thing is taken from it
bool g_heap_far;                            // HeapFar

bool xheap_there()
{
    static int state;                       // 0 not yet, 1 ready, 2 refused
    if (!state) {
        state = ext_commit(kExtHeapOff, kExtHeapBytes) ? 1 : 2;
        if (state == 1) g_xheap_free[kXHeapLo] = kExtHeapBytes;
        fprintf(g_hle_log, "heap: %.1f MB of the PS2's, %s\n", g_main_heap / 1048576.0,
                state == 2         ? "and no memory past 32 MB"
                : g_cfg.memory_128 ? "and 100 MB past 32 MB for whatever they have no block for (memory_128=1): 128 MB in all"
                                   : "and 100 MB past 32 MB for the port's own additions only (memory_128=0; with 1 the whole game may use them)");
    }
    return state == 1;
}

bool xheap_ready() { return g_cfg.memory_128 && xheap_there(); }           // for the whole game

bool in_xheap(u32 p) { return p >= kXHeapLo && p < kXHeapHi; }

int heap_alignment(int pool) { return pool & 0x40 ? 128 : pool & 0x20 ? 64 : pool & 0x10 ? 32 : 4; }

// the block MemoryPool::AllocateMemory cuts for bMalloc(size, pool): the size, the alignment's slack and the header, in words, 16 at least
u32 heap_block_bytes(int size, int pool)
{
    const u32 n = ((u32)size + (u32)heap_alignment(pool) - 4 + 8 + 3) & ~3u;
    return n < 16 ? 16 : n;
}

// whether the game's MemoryPools[pool & 7] has a block for it, by AllocateMemory's own test
bool main_heap_fits(u32 list, u32 need)
{
    u32 f = LW(list);
    for (int i = 0; f && f != list && i < 1000000; i++, f = LW(f)) {
        const s32 size = (s32)LW(f + 8);
        if (size >= (s32)need + 16 || size == (s32)need) return true;
    }
    return false;
}

u32 main_heap_free(u32 list, u32 *block = nullptr)
{
    u32 all = 0, f = LW(list);
    for (int i = 0; f && f != list && i < 1000000; i++, f = LW(f)) {
        all += LW(f + 8);
        if (block) *block = (std::max)(*block, LW(f + 8));
    }
    return all;
}

void xheap_give(u32 at, u32 bytes)
{
    auto next = g_xheap_free.lower_bound(at);
    if (next != g_xheap_free.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == at) {
            at = prev->first;
            bytes += prev->second;
            g_xheap_free.erase(prev);
        }
    }
    if (next != g_xheap_free.end() && at + bytes == next->first) {
        bytes += next->second;
        g_xheap_free.erase(next);
    }
    g_xheap_free[at] = bytes;
}

u32 xheap_alloc(int size, int pool)
{
    const u32 need = heap_block_bytes(size, pool);
    for (auto it = g_xheap_free.begin(); it != g_xheap_free.end(); ++it) {
        if (it->second < need) continue;
        const u32 p = it->first, rest = it->second - need;
        g_xheap_free.erase(it);
        if (rest) g_xheap_free[p + need] = rest;
        memset(host(p), 0xaa, need);
        const int alignment = heap_alignment(pool);
        u32 padding = (u32)alignment - ((p + 8) & (u32)(alignment - 1));
        if (padding == (u32)alignment) padding = 0;
        const u32 h = p + padding;
        SB(h, (u8)pool);
        SB(h + 1, (u8)padding);
        SH(h + 2, 0x2222);
        SW(h + 4, need);
        g_xheap_used += need;
        g_xheap_most = (std::max)(g_xheap_most, g_xheap_used);
        if (g_xheap_used >= g_xheap_told + (1u << 20)) {
            g_xheap_told = g_xheap_used & ~((1u << 20) - 1);
            fprintf(g_hle_log, "heap: %.2f MB in use past 32 MB (%s)\n", g_xheap_used / 1048576.0,
                    g_heap_far ? "the port's own additions" : "the PS2's part had no block");
        }
        return h + 8;
    }
    return 0;
}

u32 xheap_largest()
{
    u32 most = 0;
    for (const auto &f : g_xheap_free) most = (std::max)(most, f.second);
    return most;
}
}   // namespace

u32 (*g_heap_larger)(u32 bytes, const char *name);

// bIsValidPointer (0x250b40): an address the game may read, by the PS2's 32 MB. Its text printing asks before a %s and writes "(badptr)" for
// any other, so a name that lies past 32 MB, in the heap's second part or in what the port adds (the table of cars, alpha_editions.cpp), made
// a wrong file's or picture's name. All of our memory that is in use may be read.
void HOOK_bIsValidPointer__FPv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 p = c.r[4].w[0];
    if (p >= EXT_BASE && p < EXT_BASE + g_ext_size) c.r[2].d[0] = 1;
    else orig(c);
}

void HOOK_bMalloc__FiPCcii(Ctx &c, void (*orig)(Ctx &))
{
    g_heap_name = pc_str(c.r[5].w[0]);
    const u32 larger = g_heap_larger ? g_heap_larger(c.r[4].w[0], g_heap_name.c_str()) : 0;
    const bool past = larger && xheap_there() && xheap_largest() >= heap_block_bytes((int)larger, (int)c.r[7].w[0]);
    if (past) c.r[4].d[0] = larger;
    {
        const HeapFar there(past);
        orig(c);
    }
    g_heap_name.clear();
}

u32 heap_block_room(u32 p)
{
    if (!p || LH(p - 6) != 0x2222) return 0;
    return LW(p - 4) - 8 - LB(p - 7);
}

// ---- the guard ------------------------------------------------------------------------------------------------------------------
// Issue 115: a replay's snapshot written past its block's end spoiled the next block's header, and the game stopped minutes later, as the
// race was closed, or ran into the spoiled thing's own data somewhere else. The log could not say what had happened. (A write that stays
// inside a block, or one that leaps over a header, is not seen here.)
namespace {
u32 g_guard_lines;                          // no more than so many in a log
u32 room_by(u64 header) { return (u32)(header >> 32) - 8 - (u32)(header >> 8 & 0xff); }
u32 g_free_told;                            // the free piece told last

void guard_line(const char *what, u32 at, const char *when)
{
    if (++g_guard_lines > 60) return;
    const HeapBlock *before = nullptr;      // the live block that lies next below
    u32 from = 0;
    for (const auto &b : g_heap_live)
        if (b.first < at && b.first > from) from = b.first, before = &b.second;
    fprintf(g_hle_log, "heap guard: %s: %s.", when, what);
    if (before)
        fprintf(g_hle_log, " Before it lies \"%s\", %u bytes at %08x%s", before->name.c_str(), room_by(before->header), from,
                at - (from + room_by(before->header)) < 256 ? ": most likely it was written past its end" : ", but not close");
    fprintf(g_hle_log, "\n");
}

bool guard_block(u32 p, HeapBlock &b, const char *when)
{
    const u64 now = LD(p - 8);
    if (now == b.header || b.told) return false;
    b.told = true;
    char what[400];
    snprintf(what, sizeof what, "the block \"%.200s\", %u bytes at %08x, is spoiled: its header is %08x %08x, it was %08x %08x", b.name.c_str(), room_by(b.header), p,
             (u32)now, (u32)(now >> 32), (u32)b.header, (u32)(b.header >> 32));
    guard_line(what, p - 8, when);
    return true;
}
}   // namespace

u32 pc_heap_guard(u32 gp, const char *when, bool settled)
{
    const HeapList mine(settled ? 1 : 200);
    if (!mine) return 0;
    std::vector<u32> spoiled;
    for (const auto &b : g_heap_live)
        if (LD(b.first - 8) != b.second.header && !b.second.told) spoiled.push_back(b.first);
    std::sort(spoiled.begin(), spoiled.end());
    for (u32 p : spoiled) guard_block(p, g_heap_live[p], when);
    u32 found = (u32)spoiled.size();
    if (settled) {                          // the PS2's part keeps its free pieces in a list inside themselves: next, previous, bytes, 0x44443333
        const u32 list = gp - 14496;
        u32 previous = list, f = LW(list);
        for (int i = 0; f && f != list && i < 100000; i++) {
            const bool there = f >= 0x100000 && f < EXT_BASE - 16 && !(f & 3);
            if (!there || LW(f + 12) != 0x44443333 || LW(f + 4) != previous || LW(f + 8) < 16 || LW(f + 8) > EXT_BASE - f) {
                if (f != g_free_told) {
                    char what[200];
                    snprintf(what, sizeof what, "the free piece at %08x is spoiled (%08x %08x %08x %08x)", f, there ? LW(f) : 0, there ? LW(f + 4) : 0,
                             there ? LW(f + 8) : 0, there ? LW(f + 12) : 0);
                    guard_line(what, there ? f : previous, when);
                    g_free_told = f, found++;
                }
                break;
            }
            previous = f, f = LW(f);
        }
    }
    if (found) fflush(g_hle_log);
    return found;
}

HeapFar::HeapFar(bool wanted) : was_(g_heap_far) { g_heap_far = was_ || wanted; }
HeapFar::~HeapFar() { g_heap_far = was_; }

HeapUse pc_heap_use(u32 gp)
{
    HeapUse u{};
    const u32 list = gp - 14496;            // MemoryPools[0]
    if (LW(list)) u.ps2_size = g_main_heap, u.ps2_used = g_main_heap - (std::min)(g_main_heap, main_heap_free(list, &u.ps2_block));
    if (xheap_there()) u.far_size = kExtHeapBytes, u.far_used = g_xheap_used, u.far_most = g_xheap_most;
    u.far_for_all = xheap_ready();
    return u;
}

void HOOK_bMalloc__Fii(Ctx &c, void (*orig)(Ctx &))
{
    const s32 size = (s32)c.r[4].w[0], pool = (s32)c.r[5].w[0];
    const u32 list = c.r[28].w[0] - 14496 + (u32)(pool & 7) * 8;   // MemoryPools[pool & 7]
    u32 p = 0;
    if (!g_main_heap && (pool & 7) == 0 && LW(list)) {
        g_main_heap = main_heap_free(list);
        xheap_there();
    }
    if (size >= 0 && (u32)size < kExtHeapBytes && LW(list) &&
        ((g_heap_far && (pool & 7) == 0 && xheap_there()) || (xheap_ready() && !main_heap_fits(list, heap_block_bytes(size, pool)))))
        p = xheap_alloc(size, pool);
    char by[24];
    snprintf(by, sizeof by, "@%08x", c.r[31].w[0]);
    const std::string name = g_heap_name.empty() ? by : g_heap_name;
    if (p) c.r[2].d[0] = p;
    else orig(c);
    p = c.r[2].w[0];
    if (!p) return;
    const HeapList mine;
    g_heap_live[p] = {name, LW(p - 4) + LB(p - 7), LD(p - 8)};
    g_heap_allocs++;
}

void HOOK_bFree__FPv(Ctx &c, void (*orig)(Ctx &))
{
    const u32 p = c.r[4].w[0];
    if (p) {
        const HeapList mine;
        if (const auto it = g_heap_live.find(p); it != g_heap_live.end()) {
            if (guard_block(p, it->second, "as it is given back")) fflush(g_hle_log);
            g_heap_live.erase(it);
            g_heap_frees++;
        }
    }
    if (!in_xheap(p)) {
        orig(c);
        return;
    }
    const u32 h = p - 8;
    if (LH(h + 2) != 0x2222) {                                  // the game's bFree says so and goes on
        fprintf(g_hle_log, "heap: bFree() doesn't think pointer $%08X is yours to free\n", p);
        return;
    }
    SH(h + 2, 0);
    const u32 bytes = LW(h + 4);
    g_xheap_used -= bytes;
    xheap_give(h - LB(h + 1), bytes);
}

void HOOK_bResizeMalloc__FPvi(Ctx &c, void (*orig)(Ctx &))
{
    const u32 p = c.r[4].w[0];
    if (in_xheap(p)) {
        // the block made smaller from its end: what is past p + the new size goes back, when it is 8 bytes or more (the game's bResizeMalloc)
        const u32 h = p - 8, start = h - LB(h + 1), end = start + LW(h + 4), keep_to = (p + c.r[5].w[0] + 3) & ~3u;
        if (keep_to <= end && end - keep_to >= 8 && keep_to - start >= 16) {
            g_xheap_used -= end - keep_to;
            SW(h + 4, keep_to - start);
            xheap_give(keep_to, end - keep_to);
        }
    } else {
        orig(c);
    }
    if (!p) return;
    const HeapList mine;
    auto it = g_heap_live.find(p);
    if (it != g_heap_live.end()) it->second.bytes = LW(p - 4) + LB(p - 7), it->second.header = LD(p - 8);
}

void HOOK_bCountFreeMemory__Fi(Ctx &c, void (*orig)(Ctx &))
{
    const s32 pool = (s32)c.r[4].w[0];
    orig(c);
    if ((pool & 7) == 0 && xheap_ready()) c.r[2].d[0] = (u64)(s64)((s32)c.r[2].w[0] + (s32)(kExtHeapBytes - g_xheap_used));
}

void HOOK_bLargestMalloc__Fi(Ctx &c, void (*orig)(Ctx &))
{
    const s32 pool = (s32)c.r[4].w[0];
    orig(c);
    if ((pool & 7) != 0 || !xheap_ready()) return;
    // bLargestMalloc's own sum: the header, and the slack of a 64- or 32-byte alignment (it does not look at 0x40)
    s32 most = (s32)xheap_largest() - 8 - ((pool & 0x20 ? 64 : pool & 0x10 ? 32 : 4) - 4);
    if (most < 16) most = 0;
    if (most > (s32)c.r[2].w[0]) c.r[2].d[0] = (u64)(s64)most;
}

// ---- HP2_REPLAYLEAKS=1: what a replay's snapshot leaves out --------------------------------------------------------------------
// A replay starts from a snapshot of the race (and the game takes one by writing it and reading it back at once, TakeSnapshot), so
// right after a snapshot is taken in the race the game's memory is what a replay restoring it should come to. Here the race's memory
// is kept at that moment (the race's first snapshot and the last HP2_REPLAYLEAKS of them, 40 if the value is 1), and when a replay
// restores a snapshot of the same world timer, memory is compared with it: what differs is state the snapshot does not carry, left
// as the replay's own history made it. The differences go to the log by heap block (names need HP2_HEAPLOG), a block counted as
// "kept" when it was live at that address with that name and size in both, "re-made" otherwise (objects the game makes anew).
// Only the port's state outside the game's memory (native.cpp's counts) is not seen. For finding leaks on a stand, not for players.
namespace {
struct LeakImage {
    u32 timer;
    std::vector<u8> mem;
    std::map<u32, HeapBlock> heap;
};
const char *const g_leaks = getenv("HP2_REPLAYLEAKS");
std::vector<LeakImage> g_leak_images;
const u32 kLeakFrom = 0x00100000, kLeakTo = 0x02000000;
}   // namespace

void leak_image_take(u32 gp)
{
    if (!g_leaks) return;
    const u32 rm = LW(gp - 22440), rc = LW(gp - 22216);
    if (!rm || !LW(rm + 4) || (rc && LW(rc) == 9)) return;      // the race is recorded, not an attract demo
    const u32 timer = LW(gp - 0x4c78);
    const size_t keep = atoi(g_leaks) > 1 ? (size_t)atoi(g_leaks) : (size_t)40;
    if (!g_leak_images.empty() && timer < g_leak_images.back().timer) g_leak_images.clear();       // another race
    for (auto it = g_leak_images.begin(); it != g_leak_images.end();) it = it->timer == timer ? g_leak_images.erase(it) : it + 1;
    if (g_leak_images.size() >= keep) g_leak_images.erase(g_leak_images.begin() + 1);              // the first stays
    LeakImage im;
    im.timer = timer;
    im.mem.assign(host(kLeakFrom), host(kLeakTo));
    for (auto &b : g_heap_live) im.heap[b.first] = b.second;
    g_leak_images.push_back(std::move(im));
    fprintf(g_hle_log, "leaks: the race's memory kept at timer %u (%zu kept)\n", timer, g_leak_images.size());
}

static void leak_compare(const LeakImage *im, u32 timer, const char *when);
void leak_check(u32 gp)
{
    if (!g_leaks) return;
    const u32 rm = LW(gp - 22440), rc = LW(gp - 22216);
    if (!rm || (rc && LW(rc) == 9)) return;     // the replaying flag comes after the restore; a race's own restores do not come here
    const u32 timer = LW(gp - 0x4c78);
    const LeakImage *im = nullptr;
    for (auto &i : g_leak_images)
        if (i.timer == timer) im = &i;
    if (!im) {
        fprintf(g_hle_log, "leaks: a replay restored timer %u, no memory of the race kept there\n", timer);
        return;
    }
    leak_compare(im, timer, "restored");
}

// The same at the checksum of a step (VerifyDebugChecksums, the same place in both): the race's memory every 30th step, the replay's
// when it comes to a step of the same timer. What still differs there, seconds after the replay's start, is what lives on.
static std::vector<LeakImage> g_leak_steps;
void leak_step(u32 gp, bool capturing, bool playing, u32 replay_step)
{
    if (!g_leaks) return;
    const u32 rc = LW(gp - 22216), timer = LW(gp - 0x4c78);
    if (rc && LW(rc) == 9) return;
    static u32 race_steps;
    if (capturing) {
        if (!g_leak_steps.empty() && timer < g_leak_steps.back().timer) g_leak_steps.clear();
        if (race_steps++ % 30) return;
        const size_t keep = atoi(g_leaks) > 1 ? (size_t)atoi(g_leaks) : (size_t)40;
        if (g_leak_steps.size() >= keep) g_leak_steps.erase(g_leak_steps.begin());
        LeakImage im;
        im.timer = timer;
        im.mem.assign(host(kLeakFrom), host(kLeakTo));
        for (auto &b : g_heap_live) im.heap[b.first] = b.second;
        g_leak_steps.push_back(std::move(im));
    } else if (playing) {
        for (auto &i : g_leak_steps)
            if (i.timer == timer) {
                char when[48];
                snprintf(when, sizeof when, "step %u", replay_step);
                leak_compare(&i, timer, when);
            }
    }
}

static void leak_compare(const LeakImage *im, u32 timer, const char *when)
{
    std::map<u32, HeapBlock> now(g_heap_live.begin(), g_heap_live.end());
    struct Diff {
        std::string where;
        u32 base, bytes, words = 0;
        bool kept;
        std::vector<std::pair<u32, std::pair<u32, u32>>> first;     // offset, race's word, replay's word
    };
    std::map<u32, Diff> by;     // by block (or 256-byte stretch outside the heap)
    const u8 *was = im->mem.data(), *is = host(kLeakFrom);
    u32 total = 0;
    for (u32 off = 0; off + 4 <= kLeakTo - kLeakFrom; off += 4) {
        u32 a, b;
        memcpy(&a, was + off, 4), memcpy(&b, is + off, 4);
        if (a == b) continue;
        const u32 addr = kLeakFrom + off;
        total++;
        u32 base = addr & ~255u, bytes = 256;
        std::string where = "outside the heap";
        bool kept = true;
        auto it = now.upper_bound(addr);
        if (it != now.begin() && addr < std::prev(it)->first + std::prev(it)->second.bytes) {
            --it;
            base = it->first, bytes = it->second.bytes, where = it->second.name;
            auto old = im->heap.find(base);
            kept = old != im->heap.end() && old->second.name == it->second.name && old->second.bytes == bytes;
        } else {
            auto it2 = im->heap.upper_bound(addr);
            if (it2 != im->heap.begin() && addr < std::prev(it2)->first + std::prev(it2)->second.bytes)
                --it2, base = it2->first, bytes = it2->second.bytes, where = "freed since: " + it2->second.name, kept = false;
        }
        Diff &d = by[base];
        if (!d.words) d.where = where, d.base = base, d.bytes = bytes, d.kept = kept;
        d.words++;
        if (d.first.size() < 8) d.first.push_back({addr - base, {a, b}});
    }
    fprintf(g_hle_log, "leaks: replay at timer %u (%s) against the race's memory: %u words differ in %zu places\n", timer, when, total, by.size());
    for (int pass = 0; pass < 2; pass++)
        for (auto &e : by) {
            const Diff &d = e.second;
            if (d.kept != (pass == 0)) continue;
            fprintf(g_hle_log, "leaks: [%s] %s %08x (%u bytes) %s: %u words;", when, d.kept ? "kept" : "re-made", d.base, d.bytes, d.where.c_str(), d.words);
            for (auto &f : d.first) fprintf(g_hle_log, " +%x %08x>%08x", f.first, f.second.first, f.second.second);
            fprintf(g_hle_log, "\n");
        }
    fflush(g_hle_log);
}

// once a frame, from the renderer's end of frame
void pc_heap_report(u32 frame)
{
    if (!g_heap_log) return;
    u32 live = 0;
    for (auto &b : g_heap_live) live += b.second.bytes;
    if (live > g_heap_peak) g_heap_peak = live;
    if (frame % 900) return;
    struct Sum {
        u64 bytes = 0;
        u32 blocks = 0, largest = 0;
    };
    std::map<std::string, Sum> by;
    for (auto &b : g_heap_live) {
        Sum &s = by[b.second.name];
        s.bytes += b.second.bytes, s.blocks++;
        if (b.second.bytes > s.largest) s.largest = b.second.bytes;
    }
    std::vector<std::pair<u64, std::string>> order;
    for (auto &s : by) order.push_back({s.second.bytes, s.first});
    std::sort(order.rbegin(), order.rend());
    static FILE *f = fopen(g_heap_log, "w");
    if (!f) return;
    fprintf(f, "---- frame %u %s: live %u bytes in %zu blocks (peak %u), free %u, largest free %u; %llu allocations, %llu frees so far\n", frame,
            pc_racing() ? "race" : "menus", live, g_heap_live.size(), g_heap_peak, pc_call(0x257988, 0), pc_call(0x2579b0, 0),
            (unsigned long long)g_heap_allocs, (unsigned long long)g_heap_frees);
    for (auto &o : order) {
        const Sum &s = by[o.second];
        fprintf(f, "%10llu %6u %9u  %s\n", (unsigned long long)s.bytes, s.blocks, s.largest, o.second.c_str());
    }
    fflush(f);
}
