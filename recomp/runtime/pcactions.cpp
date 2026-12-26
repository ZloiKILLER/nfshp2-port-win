// The keyboard as a device of its own (the user, 2026-11-23): its driving keys are the game's own actions, not the buttons of a
// PS2 pad. The gamepads are not touched: they go on through the game's pad reader, its layouts and its scanners.
//
// How the game takes input (work/input_rework/docs/joystick_module.md, receivers.md; all from our own listing): once a frame
// GenerateJoyEvents (0x153e48) empties the queue of events and, for every pad sample and both ports, calls
// Joystick::GenerateEventsFromScanners (0x153a98). That walks the port's list of handlers (EventNode: next +0, event +8, handler
// +16, context +20; the Joystick at 0x2f9530 + 204 * port is the list's end, its port at +184) and asks each node's scanner what
// its button says; an answer goes into the queue (QueuedJoystickEvents::AddEvent, 0x153a00: event | value << 8). The queue is then
// written to the attract demos' log and to the race's replay, and each entry is handed to its handler. Black Box's own PC games
// (Underground 1 and 2) kept this module and put a PC device under the scanners; the plugin that gives them XInput feeds at this
// same level (work/input_rework/docs/pc_ports_input.md).
//
// So here: after the game has scanned a port's pad, the same list is walked once more and each handler that a key stands for is
// answered from the keyboard. What is queued is recorded and played back like a pad's events; a handler that is not registered
// gets nothing, as with a pad (the list is the gate: a cop has the calls where a racer has the zone cameras).
//
// Which event a key is, and its value (the pad's own scanners' rules, joystick_module.md "The nine scanners"):
//  - steering: STEER (111), 0 left, 255 right, 128 neither or both: the D-pad's event and values, so the wheel turns at the game's
//    own rate exactly as it did. The pad's stick is STEER_ANALOG (112), another byte of the driver's: neither undoes the other.
//  - throttle, brake: THROTTLE (113), BRAKE (116), the digital events, which the driver keeps apart from the pad's analog ones
//    (114, 117) and prefers while not 0 (RealDriver: "(digital ? digital : max(analog, alternate)) / 255"). The value is 253, not
//    255: what a full press of the key gave through the pad's pressure (the low bit flipped, then the graph), so the car is as
//    fast as it was. Released: 0 (through the pad it read 1 of 255).
//  - handbrake: EBRAKE (121), 250: what the pad's EBRAKE_ANALOG came to (253 doubled into a byte).
//  - held things, 1 while down and 0 when let go: look back (94), horn (126), reset (125), the gears (123, 124).
//  - presses, 1 once as the key goes down: the view (93), the HUD (130), boost (127), pause (131), skip (132), the zone cameras
//    (95 Freeze, 96 Zoom, 97 the slow motion no pad has a button for) and the cop's calls on the same two keys (129, 128).
//  - the slow motion (97) is Extras' Slow Motion: with that off its key sends nothing; with it on the key sends the press, and so
//    do a gamepad's two sticks pressed together (window_pad_slomo), which is the one thing here that a gamepad sends. A second
//    press ends the slow motion (pcmenu.cpp, HOOK_RacingJoyHandler).
//  - the gears' keys do nothing with the automatic gearbox (the user: a keyboard has keys enough). The game itself turns Shift
//    Up / Down into the zone cameras there (RealDriver's handlers, by its transmission at +588: Player::RerouteJoyEvent), so the
//    events are simply not sent then; a gamepad still has it.
//
// When a handler is tied to its buttons (Joystick::ConnectEventNodeConfig, 0x153c50: as it is added, after a zone camera or a
// pause, and when a port's layout or a player's own layout changes) the pad's scanners send their state at their first scan,
// "throttle 0" too. The keyboard's first scan is the same moment: the game's tie itself (HOOK_ConnectEventNodeConfig), and as
// well a handler seen anew or after a scan without it. A held key is sent then, after the pad's state (the keyboard is scanned
// after the pad), and a key let go meanwhile sends its release if the last thing this keyboard sent for it was not that. (Until
// 2026-12-12 the tie was not seen: a handler tied again at the same place was no first scan, and a held Up lost the throttle to
// the pad's 0 until it was pressed again; the user, 2026-12-11.) Whenever the keys stop being actions with handlers still there
// (the window loses the focus, a menu comes up), everything held is let go.
//
// Outside driving (the menus, the pause, a replay, the AI's demo; the user, 2026-12-04) the keyboard and the mouse are events too,
// not the pad's buttons: window_keys says which of the buttons the hints show the keyboard holds (Enter is Cross in the menus,
// Esc Triangle or Start, a click on a replay's bar its button...), and each button is sent as the events it has in the game's
// table (kBtnEvents: layout A's, joystick_module.md), each by its own scanner's rules:
//  - a press (DigitalDown): 1 as the key goes down; a key held as the handler comes is no press;
//  - held (DigitalUpOrDown): 1 while down, 0 when let go, sent again to a handler that comes back (as the driving keys above);
//  - repeated (DigitalRepeat: the menus' scrolling and the name editor's letters): 1 as it goes down, 2 after 25 VBlanks and then
//    every 6 while held, 0 when let go; a key held as the handler comes presses at once, as the game's scanner has it;
//  - any (DigitalAnyButton: SKIP_DEMO_MODE, the demos'): 1 as the first of them goes down.
// The pad's left stick is not pushed by the arrows any more: the menus' ANALOG events and the car select's stick orbit do the
// same as the D-pad's (FlailerMenu, CarSelector), and the menus take one event a frame of them.
// While a replay plays back only the events the game scans then are sent (the table's "in replay": the menus', the replay
// screen's, the cheat buttons), as GenerateEventsFromScanners does: not the car's.
//
// hp2.ini [keyboard] actions=0: the old way, the keys press the buttons of a PS2 pad (window_pad). It stays until the new one is
// proven (the user, 2026-11-23).
#include "win_compat.h"
#include "pclang.h"
#include "pcmenu.h"
#include "hw.h"
#include "pcconfig.h"
#include "lan.h"

#include <cstdio>
#include <cstring>

namespace {

enum Kind { LEVEL, PRESS, REPEAT, ANY };

// what the keyboard last told the game for an event of a port, and the handler it told
struct Told {
    u32 node = 0, handler = 0, context = 0;     // the first handler of the event in the port's list
    unsigned scan = 0;          // the scan it was last seen in
    int sent = -1;              // LEVEL: the last value sent, -1 none yet
    bool down = false;          // PRESS, ANY: the key as it was
    int repeat = 0;             // REPEAT: 0 up, 1 pressed, 2 repeating
    s32 next = 0;               // REPEAT: the VBlank count after which it repeats
    int now = -1;               // what this scan sends for the event (-1 nothing): a second handler of it gets the same
    bool tied = false;          // a handler of it was tied to its buttons since the last scan: the next scan is a first one
};

// The buttons' events outside driving, from the game's table in layout A (work/input_rework/docs/layout_A_dualshock2.md), with
// their scanners and the table's "scanned while a replay plays back". Not here: the driving events (key_event), the sticks' (the
// keyboard has none), the developers' debug cameras and track editors (45..92), EXIT_DEMO_DISC (2, a demo disc's), and the
// events no handler is registered for (10, 14, 16, 24, 26). (L3 has none of the keyboard's.)
const int ANY_BUTTON = -1;
struct BtnEvent { u8 event; s8 button; u8 kind; bool in_replay; };
const BtnEvent kBtnEvents[] = {
    {3, PCB_UP, REPEAT, true},          // SCROLL_UP
    {29, PCB_UP, REPEAT, true},         // ROTATE_LETTER_UP (the name editor)
    {37, PCB_UP, LEVEL, false},         // CARSEL_ORBIT_UP
    {143, PCB_UP, PRESS, true},         // the cheat buttons (EasterEggs, the main menu)
    {4, PCB_DOWN, REPEAT, true},
    {30, PCB_DOWN, REPEAT, true},
    {38, PCB_DOWN, LEVEL, false},
    {144, PCB_DOWN, PRESS, true},
    {5, PCB_LEFT, REPEAT, true},
    {31, PCB_LEFT, REPEAT, true},       // PREV_CHAR
    {35, PCB_LEFT, LEVEL, false},
    {101, PCB_LEFT, PRESS, true},       // REPLAY_PREVIOUS_MARKER
    {137, PCB_LEFT, PRESS, true},
    {6, PCB_RIGHT, REPEAT, true},
    {32, PCB_RIGHT, REPEAT, true},
    {36, PCB_RIGHT, LEVEL, false},
    {102, PCB_RIGHT, PRESS, true},
    {138, PCB_RIGHT, PRESS, true},
    {9, PCB_CROSS, PRESS, true},        // MENU_SELECT
    {25, PCB_CROSS, PRESS, true},       // EXIT_EDIT_TEXT
    {100, PCB_CROSS, PRESS, true},      // REPLAY_PAUSE
    {132, PCB_CROSS, PRESS, false},     // SKIP (after the finish; before the start it is the action's too)
    {147, PCB_CROSS, PRESS, true},
    {17, PCB_SQUARE, LEVEL, true},      // MENU_SQUARE
    {28, PCB_SQUARE, PRESS, true},      // DELETE_CHAR
    {33, PCB_SQUARE, LEVEL, false},     // CARSEL_CHANGE_MODE
    {103, PCB_SQUARE, PRESS, true},     // REPLAY_PLAYBACK_SPEED
    {139, PCB_SQUARE, PRESS, true},
    {11, PCB_TRIANGLE, PRESS, true},    // MENU_BACK
    {27, PCB_TRIANGLE, PRESS, true},    // CANCEL_EDIT_TEXT
    {104, PCB_TRIANGLE, PRESS, true},   // REPLAY_CAMERA_ANGLE
    {140, PCB_TRIANGLE, PRESS, true},
    {12, PCB_CIRCLE, LEVEL, true},      // MENU_HELP
    {106, PCB_CIRCLE, PRESS, true},     // REPLAY_HELP
    {148, PCB_CIRCLE, PRESS, true},
    {13, PCB_L1, PRESS, true},          // MENU_L1
    {23, PCB_L1, LEVEL, false},         // MAIN_MENU_SELECT_TRANSMISSION
    {34, PCB_L1, LEVEL, false},         // CARSEL_UNLOCK
    {105, PCB_L1, PRESS, true},         // REPLAY_CAMERA_TARGET
    {133, PCB_L1, PRESS, true},
    {15, PCB_R1, PRESS, true},          // MENU_R1
    {40, PCB_R1, LEVEL, false},
    {110, PCB_R1, LEVEL, true},         // REPLAY_ERASE_DEMO
    {135, PCB_R1, PRESS, true},
    {109, PCB_L2, PRESS, true},         // REPLAY_TEST_DEMO
    {134, PCB_L2, PRESS, true},
    {39, PCB_R2, LEVEL, false},
    {108, PCB_R2, LEVEL, true},         // REPLAY_MARK_DEMO
    {136, PCB_R2, PRESS, true},
    {142, PCB_R3, PRESS, true},
    {7, PCB_START, PRESS, false},       // START
    {99, PCB_START, PRESS, true},       // REPLAY_SKIP
    {131, PCB_START, PRESS, false},     // PAUSE (after the finish; in a race it is the action's too)
    {145, PCB_START, PRESS, true},
    {8, PCB_SELECT, PRESS, false},      // SELECT
    {107, PCB_SELECT, PRESS, true},     // REPLAY_HIDE_TIMELINE
    {146, PCB_SELECT, PRESS, true},
    {22, ANY_BUTTON, ANY, true},        // SKIP_DEMO_MODE
};

const BtnEvent *btn_event(u32 event)
{
    struct ByEvent {
        const BtnEvent *e[256] = {};
        ByEvent()
        {
            for (const BtnEvent &x : kBtnEvents) e[x.event] = &x;
        }
    };
    static const ByEvent by;
    return event < 256 ? by.e[event] : nullptr;
}
Told g_told[2][256];
unsigned g_scan[2];
// the driver's gearbox as its gear handler last said it (RealDriver +588: 0 automatic), and the scan that saw it: Android's touch
// controls show the gear buttons by it (touch_android.cpp)
bool g_manual[2];
unsigned g_manual_scan[2];

// the event's kind, its value from the keys, its value at rest; false: no key of the keyboard is this event
bool key_event(u32 event, const bool *k, u32 context, Kind &kind, int &value, int &rest)
{
    kind = LEVEL, rest = 0;
    switch (event) {
    case 111: rest = 128; value = k[PCB_LEFT] == k[PCB_RIGHT] ? 128 : k[PCB_LEFT] ? 0 : 255; return true;
    case 113: value = k[PCB_CROSS] ? 253 : 0; return true;
    case 116: value = k[PCB_SQUARE] ? 253 : 0; return true;
    case 121: value = k[PCB_R1] ? 250 : 0; return true;
    case 94: value = k[PCB_L1]; return true;
    case 126: value = k[PCB_CIRCLE]; return true;
    case 125: value = k[PCB_SELECT]; return true;
    case 123: case 124:
        // the driver's transmission: 0 automatic (the handlers' context is the RealDriver)
        value = context && LW(context + 588) != 0 && k[event == 123 ? PCB_R2 : PCB_L2];
        return true;
    }
    kind = PRESS;
    switch (event) {
    case 93: value = k[PCB_TRIANGLE]; return true;
    case 130: value = k[PCB_UP]; return true;
    case 127: value = k[PCB_R3]; return true;
    case 131: value = k[PCA_PAUSE]; return true;
    case 132: value = k[PCA_SKIP]; return true;
    case 95: case 129: value = k[PCA_ZONE_FREEZE]; return true;
    case 96: case 128: value = k[PCA_ZONE_ZOOM]; return true;
    case 97: value = k[PCA_ZONE_SLOMO]; return true;
    }
    return false;
}

int scan_keys(int port, u32 joy, u32 queue)
{
    bool keys[PCA_COUNT] = {}, btn[PCB_COUNT] = {};
    const bool on = g_cfg.key_actions && window_actions(port, keys);       // (false: no key is an action now, and all read as up)
    const bool kb = g_cfg.key_actions && window_keys(port, btn);           // the buttons outside driving (false: all up)
    bool pad_drives = false;
    const bool sticks = window_pad_slomo(port, pad_drives);                // a gamepad's two sticks: the slow motion
    if (!g_cfg.key_actions && !pad_drives) return 0;
    const unsigned scan = ++g_scan[port];
    const u32 rm = LW(0x3358f0 - 22440);                // TheReplayManager; +0: a replay plays back
    const bool replay = rm && LW(rm) != 0;
    const s32 vblanks = (s32)LW(0x3358f0 - 19616);      // VBlankCount: the repeat's clock, as DigitalRepeat's
    bool any = false;
    for (bool b : btn) any = any || b;
    int queued = 0, n = 0;
    for (u32 node = LW(joy); node && node != joy && n < 256; node = LW(node), n++) {
        const u32 event = LW(node + 8) & 0xff, handler = LW(node + 16), context = LW(node + 20);
        if (event == 123) g_manual[port] = context && LW(context + 588) != 0, g_manual_scan[port] = scan;
        Kind kind = LEVEL;
        int value = 0, rest = 0;
        bool live = false;                              // the event is looked at on this scan
        bool in_replay = false;
        const bool action = key_event(event, keys, context, kind, value, rest);
        if (action) {
            live = on;
            if (event == 97) {
                value = g_cfg.slow_motion && !pc_two_player_race() && !lan_race() && (value || sticks);        // (two players: the game has no zones; on the LAN there are none)
                live = on || pad_drives;
            } else if (!g_cfg.key_actions) {
                continue;                               // the keys go the old way: only the gamepad's slow motion is the port's
            }
        }
        if (const BtnEvent *be = g_cfg.key_actions ? btn_event(event) : nullptr) {
            const int v = be->button == ANY_BUTTON ? any : btn[be->button];
            if (action) {
                value = value || v;                     // PAUSE, SKIP: the action's key or the button's (both presses)
            } else {
                kind = (Kind)be->kind;
                value = v;
                rest = 0;
            }
            live = live || kb;
            in_replay = be->in_replay;
        } else if (!action) {
            continue;
        }
        if (replay && !in_replay) continue;             // the game does not scan it while a replay plays back
        Told &t = g_told[port][event];
        int send = -1;
        if (t.scan == scan) {
            send = t.now;                               // the event has another handler in the list: the same answer
        } else {
            // the handler is new, or was away (a zone camera, a pause, another race): the pad's "first scan"
            const bool first = t.tied || t.scan + 1 != scan || t.node != node || t.handler != handler || t.context != context;
            t.tied = false;
            if (kind == LEVEL) {
                if (first) {
                    // a held key is told again (the handler may be a new driver's); a key let go meanwhile sends the release
                    // this keyboard owes; a key at rest that sent nothing says nothing (a pad's button may hold the same event)
                    if (value != rest) send = value;
                    else if (t.sent >= 0 && t.sent != rest) send = rest;
                } else if (value != t.sent) {
                    send = value;
                }
                if (send >= 0 || t.sent < 0) t.sent = value;
            } else if (kind == REPEAT) {
                // DigitalRepeat (0x154a90): its first scan clears the state, so a key held as the handler comes presses at once
                if (first) t.repeat = 0;
                if (value) {
                    if (!t.repeat) {
                        t.repeat = 1, t.next = vblanks + 25, send = 1;
                    } else if (t.next < vblanks) {
                        t.repeat = 2, t.next = vblanks + 6, send = 2;
                    }
                } else if (t.repeat) {
                    t.repeat = 0, send = 0;
                }
            } else if (kind == ANY) {
                // DigitalAnyButton (0x154628): 1 as the first key goes down; the first scan only records
                if (!live) continue;
                if (value && !t.down && !first) send = 1;
                t.down = value != 0;
            } else {
                // A press is a key going down while the keys are actions. On a scan where they are not, the key is not looked
                // at, and the next scan where they are is this handler's first again. (The user, 2026-11-24: "Enter is pressed
                // twice as a race starts and I do not see the fly-by". The race's player and its mode 5, with the handler that
                // waits for SKIP, are there while the Enter that chose the race in the menu is still down; the keys' state had
                // been taken before the mode changed, so that scan read Enter as up, and the one after it as a new press.)
                if (!live) continue;
                if (value && !t.down && !first) send = 1;   // a key held as the handler comes is no press
                t.down = value != 0;
            }
            t.node = node, t.handler = handler, t.context = context, t.scan = scan, t.now = send;
        }
        if (send < 0) continue;
        pc_call(0x153a00, queue, (u32)port, event | (u32)send << 8, node);     // QueuedJoystickEvents::AddEvent
        queued++;
    }
    return queued;
}

} // namespace

// the player of the port drives a car with a manual gearbox now (its Shift Up handler seen in the last two scans)
bool pc_manual_gears(int port)
{
    port &= 1;
    return g_manual[port] && g_scan[port] - g_manual_scan[port] <= 2;
}

// Joystick::ConnectEventNodeConfig(joy, node): the handler's buttons looked up by the port's layout, and its scanner's memory
// set to "never read" (+24 0, +28 1), so that the pad's first scan of it sends its state. The keyboard's next scan of the event
// is a first one as well.
void HOOK_ConnectEventNodeConfig(Ctx &c, void (*orig)(Ctx &))
{
    const u32 joy = c.r[4].w[0], node = c.r[5].w[0];
    orig(c);
    if (!joy || !node) return;
    const int port = (int)(LW(joy + 184) & 1);
    g_told[port][LW(node + 8) & 0xff].tied = true;
}

// Joystick::GenerateEventsFromScanners(joy, type, now, before, queue): the pad first, then the keyboard's actions for the same
// port. Its answer is how many events it queued (anything moves the attract mode's idle clock): the keyboard's count too.
void HOOK_GenerateEventsFromScanners__8JoystickiPUcT2R20QueuedJoystickEvents(Ctx &c, void (*orig)(Ctx &))
{
    const u32 joy = c.r[4].w[0], queue = c.r[8].w[0];
    orig(c);
    if (!joy || !queue) return;
    g_pc_ctx = &c;
    const int port = (int)(LW(joy + 184) & 1);
    const int queued = scan_keys(port, joy, queue);
    if (queued) {
        c.r[2].d[0] = (s64)(s32)(c.r[2].w[0] + (u32)queued);
        static int told;
        if (told < 6) told++, fprintf(stderr, "input: the keyboard's actions: %d for port %d this frame\n", queued, port);
    }
    lan_events(port, queue);
}
