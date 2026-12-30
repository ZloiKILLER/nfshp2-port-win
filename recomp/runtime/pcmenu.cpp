// The port's own items in the game's menus (Flailer UI), see recomp/docs/frontend-menus.md.
//
// Three tools, all working on guest memory:
//  - HOOK_<name>: the host runs around a recompiled game function (`hook <name>` in
//    hle_names.txt; tools/recomp/gen.py emits the wrapper);
//  - guest calls: host code calls game functions by their retail address (pc_call);
//  - Flailer patches: when the frontend bundle is loaded, screens are cloned in memory.
// On top of them, "pages" (pcmenu.h): screens of rows with values, run by the host.
#include "pcmenu.h"
#include "native.h"
#include "hw.h"
#include "pcconfig.h"
#include "pclang.h"
#include "pcwheel.h"
#include "host.h"
#include "port_fonts.h"
#ifdef HP2_DEBUGCAM
#include "photomode.h"
#endif
#include <array>
#include <filesystem>
#include <string>
#include <vector>
#include "lan.h"
#include "race_notices.h"
#include <algorithm>
#include <map>
#include <set>
#include <chrono>
#include <cmath>

#include <cstdio>
#include <cstdlib>
#include <cstring>

// ---- guest access ------------------------------------------------------------------
Ctx *g_pc_ctx;

static u32 gp() { return g_pc_ctx->r[28].w[0]; }

u32 pc_call(u32 fn, u32 a0, u32 a1, u32 a2, u32 a3, u32 t0)
{
    Ctx &c = *g_pc_ctx;
    Ctx saved = c;
    c.r[4].d[0] = sx32(a0);
    c.r[5].d[0] = sx32(a1);
    c.r[6].d[0] = sx32(a2);
    c.r[7].d[0] = sx32(a3);
    c.r[8].d[0] = sx32(t0);
    c.r[29].d[0] -= 0x200;
    ps2_call(c, fn);
    u32 r = c.r[2].w[0];
    c = saved;
    return r;
}

// the same with one float argument after the first integer one (f12)
static void pc_call_f(u32 fn, u32 a0, float f12)
{
    Ctx &c = *g_pc_ctx;
    Ctx saved = c;
    c.r[4].d[0] = sx32(a0);
    c.f[12].f = f12;
    c.r[29].d[0] -= 0x200;
    ps2_call(c, fn);
    c = saved;
}

std::string pc_str(u32 a)
{
    std::string s;
    for (u8 ch; a && (ch = LB(a)) != 0 && s.size() < 512; a++)
        s += (char)ch;
    return s;
}

// retail (SLUS_203.62) addresses of the game functions used here
namespace fn {
const u32 bMalloc = 0x2577c0;               // bMalloc(size, name, line, flags)
const u32 bFree = 0x257850;                 // bFree(ptr)
const u32 bStringHash = 0x2534a8;
const u32 SetString = 0x140e20;             // FlailerTextChunk::SetString(chunk, str)
const u32 SetVisibility = 0x140728;         // FlailerObjectChunk::SetVisibility(chunk, vis)
const u32 SetY = 0x140a48;                  // FlailerObjectChunk::SetY(chunk, y), a float: what the game's scrolling list moves a row with
const u32 ObjectWidth = 0x140588;           // FlailerObjectChunk::GetWidth(object), in pixels
const u32 SetAlpha = 0x1406d8;              // FlailerObjectChunk::SetAlpha(chunk, 0..128): a text's or a bitmap's
const u32 UpdateLanguageText = 0x1402a0;    // FlailerScreenChunk::UpdateLanguageText(screen)
const u32 ChangeToScreen = 0x14cc78;        // ChangeToScreen(name, push current)
const u32 GrayMenuItem = 0x16d198;          // GrayMenuItem(item hash, mode, screen hash)
const u32 ConfigCtor = 0x16adb0;            // FlailerScreenConfig(name, callback, hash, help items)
const u32 OptionsCallback = 0x1eef00;       // tOptionsScreen::Callback(msg, data)
const u32 BlurbNewText = 0x249518;          // tAnimatedBlurb::NewText(blurb, str)
const u32 BlurbAnimate = 0x249348;          // tAnimatedBlurb::Animate(blurb)
const u32 SetHighlightItem = 0x2488d0;      // tHighlightAnimation::SetCurrentMenuItem(anim, item hash)
const u32 MainMenuHighlight = 0x216880;     // NewMainMenu::HighlightMenuItem(menu, mask hash, language id)
}

static const u32 NAME_STRING = 0x2b9bb0;    // a string literal of the game, for bMalloc's name
static const u32 OPTIONS_SCREEN = 0x95ad096b, DISPLAY_SCREEN = 0x8bc68340, FRONTB_PROJECT = 0x255842fd;
static const u32 MAIN_MENU_SCREEN = 0xae0f8aa1;
static const u32 kWhite16 = 0xe2a5c626;
static const u32 PAUSE_SCREEN = 0x605d2bf1, PAUSE_LOGO_TEXTURE = 0xc9f75a5b;

// What the frontend bundle's pages take is given back when the bundle is unloaded: the race
// needs the heap as the game leaves it (a block left in the middle breaks its big allocations).
static bool g_page_alloc;
static std::vector<u32> g_page_mem;

static u32 galloc(u32 size)
{
    u32 p = pc_call(fn::bMalloc, size, NAME_STRING, 0, 16);
    if (p) memset(host(p), 0, size);
    if (p && g_page_alloc) g_page_mem.push_back(p);
    return p;
}

static std::map<u32, std::string> g_texts;     // the port's texts on screen objects, in English (set_text)
static std::map<u32, u32> g_wheel_was;         // a text of the Controller screen with the wheels' word on it: the language id it had
static std::map<u32, u32> g_pad_was;           // the same for the words the port puts on it as the gamepads' screen

static std::map<u32, float> g_label_wide;      // a row's name that was made bold: its own width (row_bold)
static void g_row_home_clear();
static void free_pages()
{
    for (u32 p : g_page_mem) pc_call(fn::bFree, p);
    g_page_mem.clear();
    g_texts.clear();
    g_wheel_was.clear();
    g_pad_was.clear();
    g_row_home_clear();
    g_label_wide.clear();
    native_menu_part(0, 0.0f);              // the car select's parts were of the file's objects
}

// The ring of strings below, and after it some lasting room (pc_keep): one block, taken when the first string is made, early,
// as the game's own lasting blocks are. What the port needs for good later on (a screen's name, a layout's table) comes out of
// that room and not out of the game's heap, where a small block left behind in the middle of a session is in the way of the
// race's big allocations (free_pages, above).
static const u32 kKeepRoom = 7168;
static u32 ring()
{
    static u32 at;
    if (!at) at = galloc(16 * 256 + kKeepRoom);
    return at;
}

u32 pc_keep(u32 size)
{
    static u32 used;
    size = (size + 15) & ~15u;
    if (used + size > kKeepRoom) return galloc(size);       // (more than was thought of: the heap after all)
    const u32 p = ring() + 16 * 256 + used;
    used += size;
    return p;
}

// a guest copy of a string; the slot is reused after 16 more
static u32 gstr(const std::string &s)
{
    static int slot;
    u32 p = ring() + (slot++ & 15) * 256;
    size_t n = s.size() < 255 ? s.size() : 255;
    memcpy(host(p), s.data(), n);
    SB(p + (u32)n, 0);
    return p;
}

// a guest string that stays
static u32 gstr_keep(const std::string &s)
{
    u32 p = galloc((u32)s.size() + 1);
    memcpy(host(p), s.c_str(), s.size());
    return p;
}

u32 pc_hash(const char *s) { return pc_call(fn::bStringHash, gstr(s)); }

u32 pc_alloc(u32 size) { return galloc(size); }

// CurrentGameFlowState (.sdata) is GAMEFLOW_STATE_RACING
bool pc_racing() { return g_pc_ctx && LW(gp() - 21420) == 6; }

// Player::SetInputMode: 0 none, 1 pause menu, 2 racing, 3 frozen zone, 4 AI demo, 5 pre-race,
// 6 finish, 7 instant replay. One player on a PC
static u32 g_player_mode;
static u32 g_player_modes[2];               // each player's own, by the Player's number

// two players now: in a race, and on the screens where both choose at once (SetTwoPlayerScreenMode, src/FMenus.cpp)
static u32 g_two_player_screens;
// Before a race starts and after it ends the game waits for JOY_EVENT_SKIP, which is Cross in every layout (Player::SetInputMode,
// 0x1776b0: modes 5 and 6 add PreRaceJoyHandler and FinishRaceJoyHandler for it; 2 and 7 are the race itself).
bool pc_skip_wanted() { return pc_racing() && (g_player_mode == 5 || g_player_mode == 6); }
bool pc_two_player_race() { return pc_racing() && LW(gp() - 20920) == 2; }     // Player::NumPlayers
bool pc_two_player_screen() { return g_two_player_screens != 0; }
// the word at 0x31ab0c (RaceSettings +274 words in: what RealDriver's horn and boost and Player::SetInputMode ask) is set in a race
// where a player is the cop
bool pc_cop_mode() { return pc_racing() && LW(0x31ab0c) != 0; }

void HOOK_SetTwoPlayerScreenMode__Fi(Ctx &c, void (*orig)(Ctx &))
{
    g_two_player_screens = c.r[4].w[0];
    orig(c);
}

// The event tree (Championship / Ultimate Racer, issue 39): tCarLogoAnimation::SetEvent (0x1f8e18) also puts the event's car logos
// (CARLOGO_...) into the texture list of the menus' background animation (FlailerScreenList +456, tGlobalBackgroundAnimation;
// AddTextureHash 0x249730), the only place in the game that does. ChangeToScreen activates the screen (0x16c548) before it resets
// the background (ChangeScreenHash 0x16c558), and the reset, as every 50 s cycle after it, takes a random texture of that list:
// with a one-car event a logo in the left grid instead of a blueprint one time in three, for a whole cycle. The list is put back
// to the two blueprints (DefaultTextureList 0x249828) after the call; the logo over the map (FADING_LOGO_1) is the call's own.
void HOOK_SetEvent__17tCarLogoAnimationP9EventInfo(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    g_pc_ctx = &c;
    const u32 list = LW(gp() - 21324), bg = list ? LW(list + 456) : 0;
    if (bg) pc_call(0x249828, bg);
}

// ReplayManager (gp-22440): +0 it plays back
// The ReplayManager's first word is set on the frames a replay shows and clear on the frames between (it goes 1, 0, 1, 0 while the replay
// screen is up): a replay is on from one such frame until a quarter of a second without any. Asked as it was, the pointer came and went
// with it, frame by frame.
bool pc_replay_playing()
{
    static std::chrono::steady_clock::time_point seen;
    static bool ever;
    if (!pc_racing()) return ever = false;
    const u32 rm = LW(gp() - 22440);
    const auto now = std::chrono::steady_clock::now();
    if (rm && LW(rm) != 0) seen = now, ever = true;
    return ever && now - seen < std::chrono::milliseconds(250);
}

// A screen with a list to choose from is up. After the finish the player's mode can still be that of a car being driven (the AI takes over and
// the Race Over menu lies over it), so the mode alone does not say whether the keys are a menu's.
static bool menu_on_screen()
{
    if (!g_pc_ctx) return false;
    const u32 list = LW(gp() - 21324), node = list ? LW(list + 412) : 0;
    const u32 screens = node ? node + 8 : 0, screen = screens ? LW(screens) : 0;
    const u32 menu = screen && screen != screens ? LW(screen + 8) : 0;
    return menu && LW(menu) && LW(menu) != menu;
}

// the hash of the screen whose menu is up, 0 with none
u32 pc_screen_hash()
{
    if (!g_pc_ctx) return 0;
    const u32 list = LW(gp() - 21324), node = list ? LW(list + 412) : 0;
    const u32 screens = node ? node + 8 : 0, screen = screens ? LW(screens) : 0;
    const u32 menu = screen && screen != screens ? LW(screen + 8) : 0;
    return menu ? LW(menu + 20) : 0;
}

u32 pc_input_mode() { return g_player_mode; }
bool pc_race_menu() { return pc_racing() && (g_player_mode == 0 || g_player_mode == 6 || (g_player_mode != 1 && menu_on_screen())); }
static std::string screen_name();
// The pause menu is the screen that is up. The player's mode does not always say so: paused while the zone camera is on (mode 3), the
// mode stays what it was.
bool pc_pause_menu() { return pc_racing() && menu_on_screen() && screen_name() == "Pause Menu"; }
bool pc_debug_menu() { return pc_racing() && screen_name() == "Debug Menu"; }
// a question over the screen: FlailerScreenList (gp-21324) +392, two tPopupMenu, each active by its first byte
bool pc_popup_up()
{
    if (!g_pc_ctx) return false;
    const u32 lists = LW(gp() - 21324);
    for (int k = 0; lists && k < 2; k++)
        if (const u32 pop = LW(lists + 392 + 4 * k))
            if (LB(pop)) return true;
    return false;
}
// A page under the pause menu: the race is paused (RaceCoordinator, gp-22216: state 6) and the screen up is another than "Pause Menu":
// "Pause Options", "Pause audio", "Pause display", "Race Objective", "Pause BAC controls", "Debug Menu", a page of the port's.
bool pc_pause_subpage()
{
    if (!pc_racing() || !menu_on_screen()) return false;
    const u32 rc = LW(gp() - 22216);
    if (!rc || LW(rc) != 6) return false;
    const std::string screen = screen_name();
    return !screen.empty() && screen != "Pause Menu";
}
// the name of the screen that is up (FlailerScreenNode +16 its FlailerScreenConfig, +8 the config's ScreenName), "" with none
static std::string screen_name()
{
    if (!g_pc_ctx) return "";
    const u32 list = LW(gp() - 21324), node = list ? LW(list + 412) : 0, config = node ? LW(node + 16) : 0, name = config ? LW(config + 8) : 0;
    return name ? pc_str(name) : "";
}

bool pc_on_title() { return g_pc_ctx && screen_name() == "Title Screen"; }
// A race's objective: before the start (PreRaceBlurb, PreRace2PBeACop) or a page of the pause menu (PauseRaceObjective). Its
// lines say what to press in the race (a cop's target, helicopter, road block and boost), so the keyboard's icons there are the
// driving keys (pc_paint_buttons).
bool pc_objective_screen()
{
    if (!g_pc_ctx) return false;
    const std::string s = screen_name();
    return s == "Pre Race Blurb" || s == "Pre Race 2P Be A Cop" || s == "Race Objective" || s == "Race Objective 2PBAC";
}
std::string pc_screen() { return screen_name(); }
// The title screen waits for a button: TitleScreen::pInstance (gp-21156), its State +12 is 1 (2 while it plays its logos and films)
bool pc_title_waiting()
{
    const u32 title = g_pc_ctx ? LW(gp() - 21156) : 0;
    return title && LW(title + 12) == 1;
}

// A screen the render manager draws: FlailerRenderManager::IsScreenVisible (0x145cf8), the manager at 0x2f0a20 (FlailerSetScreenVisibility,
// 0x16eb68, passes it), its eight visible screens' chunks at +232, a chunk's name hash at +8.
static bool screen_visible(u32 hash)
{
    for (u32 i = 0; i < 8; i++)
        if (const u32 chunk = LW(0x2f0a20 + 232 + 4 * i); chunk && LW(chunk + 8) == hash) return true;
    return false;
}
// The loading screen (LOADING_TRACK, 0xd0131dd1: the hash tLoadingScreenAnimation's constructor, 0x16fbb0, is made with; the logo
// LOADING as on the title, the bar with its LOADING... under it) is up. It is no screen of the list: the game flow makes it visible as a
// track starts loading (LOADING_TRACK_COMMON, 0x168db8) and as one is unloaded, and hides it when the race or the front end is ready.
// The game flow is not racing (6) all that time.
bool pc_loading_screen() { return g_pc_ctx && !pc_racing() && screen_visible(0xd0131dd1); }
// The jukebox's song window (CHYRON, 0x54987eb2) is not shown over the loading screen (the user, 2026-12-01: "I do not want the Jukebox's
// notices on this screen, it seems illogical to me"). tNewSongMonitor::Update (0x16be20) makes it visible in each menu tick for its
// 5 s after a song starts; before the layers are drawn (native.cpp, RenderLayer) it is hidden again by the game's own call. Past the
// loading screen the monitor goes on as before: a song started less than 5 s before the screen goes shows its window for the rest.
void pc_loading_no_song()
{
    if (pc_loading_screen() && screen_visible(0x54987eb2)) pc_call(0x16eb68, 0x54987eb2, 1);      // FlailerSetScreenVisibility(, hidden)
}

// The pointer: in the front end, the pause menu, a replay and the screens after the finish; in a race and while one loads, none. And none
// at the start. There the game is on "BootAutoload" for a second, and then on "Title Screen" all through the logos and the opening film:
// it is the title screen that plays them (TitleScreen::pInstance, gp-21156; its State +12 is 2, eTITLE_SCREEN_PLAYING_MOVIES, while a film
// runs, 1 while it waits for a button on the title; it plays them again when left alone there). So: none before a screen is up, none on
// "BootAutoload", none while the title screen plays a film. The profiles' and the language's choice are screens of their own, with something
// to point at.
bool pc_cursor_wanted()
{
    const std::string screen = screen_name();
    const u32 title = g_pc_ctx ? LW(gp() - 21156) : 0;
    const bool film = title && LW(title + 12) == 2;
    {   // HP2_DIAG: the screens as they come
        static const bool diag = getenv("HP2_DIAG") != nullptr;
        static std::string last = "?";
        static bool last_film;
        if (diag && (screen != last || film != last_film))
            fprintf(stderr, "screen: \"%s\"%s%s\n", screen.c_str(), menu_on_screen() ? ", with a menu" : "", film ? ", the title's film" : "");
        last = screen;
        last_film = film;
    }
    if (film) return false;
#ifdef HP2_DEBUGCAM
    bool pc_photo_pointer();
    if (pc_photo_on()) return pc_photo_pointer();  // Photo Mode (photomode.cpp): with its hints up, for them and for turning
#endif
    if (!pc_racing()) return !screen.empty() && screen != "BootAutoload";
    return g_player_mode == 1 || g_player_mode == 6 || menu_on_screen() || pc_replay_playing();
}
// The race's HUD is what the 2D is: on a wide picture its left and right parts keep to the screen's edges (native.cpp, wide_place).
// Not while a menu is up over the race, whatever the player's mode says: a menu's lines are short and stand left of the middle, so
// each would be taken for a part of the HUD's left side and pulled out of its panel toward the edge, the shorter the further. A
// tester's picture showed just that (fullscreen 16:9, the pause menu's texts left of their panel, Quit Race furthest); the pause
// menu opened in the usual way has mode 1 and was never touched by this, so some way leads to a menu with the mode of driving, as
// the Race Over menu is known to be. With a menu up all of the 2D is narrowed around the middle as one block. The log says which
// menu and which mode when it happens, once for each.
bool pc_hud_up()
{
#ifdef HP2_DEBUGCAM
    if (pc_photo_on()) return false;        // Photo Mode: no HUD; its hints are laid out in the 4:3 block, where the pointer is
#endif
    if (!pc_racing() || (g_player_mode != 2 && g_player_mode != 3)) return false;
    if (!menu_on_screen()) return true;
    static u32 told;
    const u32 screen = pc_screen_hash();
    if (told != screen) {
        told = screen;
        fprintf(stderr, "hud: a menu (%08x, \"%s\") is up while the input mode is %u: its 2D is laid out as one block\n", screen, screen_name().c_str(), g_player_mode);
    }
    return false;
}
// The song window's height over a race (native.cpp, unstretch_2d): raised above a hints' row where one is, as in the menus.
// RaceCoordinator (gp-22216) +0 its state (r95 RaceCoordinator.hpp): 1 the fly-by (the starting grid's screen, Next), 2 the
// countdown (the HUD, no hints: the player's mode is still 5 there, so pc_hud_up says no), 3 racing, 4 and 5 the replays, 6
// paused, 7 after the finish (the results), 8 and 9 the demos. Raised: the fly-by, and with a menu or the results up; not while
// driving, counting down or in a replay, where it keeps the game's height (else it dropped by 36 as the race started).
bool pc_song_window_raised()
{
    if (!pc_racing()) return true;
    if (pc_replay_playing()) return false;
    const u32 rc = LW(gp() - 22216), state = rc ? LW(rc) : 0;
    if (state == 2 || state == 4 || state == 5 || state == 8 || state == 9) return false;
    return !pc_hud_up();
}
// Options > HUD > Minimap Position (the release repo's issue #68; the user, 2026-12-24: "Default, Bottom"). Bottom: the track map goes
// down to the lower left corner, its lower edge level with the gauges' (446 of the layout's 480). Where each kind of map ends above
// and below is the game's own table (TrackMap::InitTrackMapModeInfo, 0x1bd1f8: the part of its square the clipping leaves). Not
// moved: the map over the whole screen (5, and 9 for the cop) and the two players' (7), which lies across both halves between their
// HUDs. What TrackMap::Render draws is moved as a whole (recomp/renderer/game/wide.cpp, raise_2d).
static bool minimap_span(int mode, float &top, float &bottom)
{
    switch (mode) {
    case 0: case 1: top = 194.4f, bottom = 285.6f; return true;             // 3D
    case 2: case 3: case 10: top = 193.0f, bottom = 293.0f; return true;    // 2D; the cop's with a car to chase
    case 4: case 8: top = 191.0f, bottom = 321.0f; return true;             // Fixed; the cop's small one
    }
    return false;
}
float pc_minimap_drop(int mode)
{
    float top, bottom;
    return g_cfg.minimap_bottom && minimap_span(mode, top, bottom) ? 446.0f - bottom : 0.0f;
}
// The song's window lies in the same corner (369 to 459 of 480): while a one-player race counts down and is driven it stands over the
// lowered map, 5 clear of it. The map itself comes only with the start, so before that its mode is the setting's (TheRaceParameters
// +750 one player's, +752 the cop's), then the map's own (Player +1528 pTrackMap, its CurrentMode +160).
float pc_song_window_over_map()
{
    if (!g_cfg.minimap_bottom || !pc_racing() || pc_two_player_race() || pc_song_window_raised()) return 0.0f;
    const u32 rc = LW(gp() - 22216), state = rc ? LW(rc) : 0;
    if (state != 2 && state != 3) return 0.0f;
    const u32 player = LW(0x330730), map = player ? LW(player + 1528) : 0;
    const int mode = map ? (int)LW(map + 160) : (int)(s8)LB(0x31a898 + (pc_cop_mode() ? 752 : 750));
    float top, bottom;
    if (!minimap_span(mode, top, bottom)) return 0.0f;
    return 459.0f - (top + 446.0f - bottom - 5.0f);
}
bool pc_car_input() { return pc_racing() && g_player_mode != 0 && g_player_mode != 1 && g_player_mode != 6 && !menu_on_screen(); }
// The same for one of two players. With two in a race each Player has its own mode (g_player_modes, by Player +8, its controller port): one
// busted (mode 6 or none) while the other drives on. g_player_mode, what the rest goes by, is then the mode of a player who drives
// if there is one. One mode for both took the second player's car away when the first was busted: his keys became a menu's.
bool pc_car_input_port(int port)
{
    if (!pc_two_player_race()) return pc_car_input();
    const u32 mode = g_player_modes[port & 1];
    return mode != 0 && mode != 1 && mode != 6 && !menu_on_screen();
}

// The keyboard's driving keys are the game's actions (pcactions.cpp) for a player who drives, in the modes whose handlers a key
// stands for: racing (2), the frozen zone (3: pause alone), before the start (5: skip and pause). Not in a replay, whose keys are
// the bar's buttons, nor after the finish or in the AI's demo (any button there is the old way's business), nor with hp2.ini's
// [keyboard] actions=0.
bool pc_actions_port(int port)
{
    if (!g_cfg.key_actions || !pc_car_input_port(port) || pc_replay_playing()) return false;
    const u32 mode = pc_two_player_race() ? g_player_modes[port & 1] : g_player_mode;
    return mode == 2 || mode == 3 || mode == 5;
}

// ---- Flailer: the chunk layouts of this (retail) build ---------------------------------
// project  : Next, Prev, NameHash +8, ScreenList +12 (Head, Tail)
// screen   : Next, Prev, NameHash +8, ..., NumObjects +28, Visible +30, ObjectList +32
// object   : Next, Prev, NameHash +8, GroupHash +12, Name[24] +16, Type +40, Visible +41,
//            Z +42, Dirty +43, strip +44, X +48, Y +52, ScaleX +56, ScaleY +60
// bitmap   : TextureHash +80 ... 144 bytes;  text: FontHash +80, MaxChars +84,
//            FormatOptions +88, Color +92, LanguageID +96, String +100
// A chunk's size is the word before its payload. The projects are a bTList at gp - 22424
// (head, tail); a list is circular through its own address.

static float fl(u32 a)
{
    u32 t = LW(a);
    float f;
    memcpy(&f, &t, 4);
    return f;
}

static void set_fl(u32 a, float f)
{
    u32 t;
    memcpy(&t, &f, 4);
    SW(a, t);
}

static void dump_project(FILE *f, u32 p)
{
    fprintf(f, "project %08x\n", LW(p + 8));
    u32 sl = p + 12;
    for (u32 s = LW(sl); s && s != sl; s = LW(s)) {
        fprintf(f, " screen %08x objects %d at %08x\n", LW(s + 8), LH(s + 28), s);
        u32 ol = s + 32;
        for (u32 o = LW(ol); o && o != ol; o = LW(o)) {
            char name[25] = {};
            for (int i = 0; i < 24; i++) name[i] = (char)LB(o + 16 + i);
            int type = (s8)LB(o + 40);
            fprintf(f, "  %08x %-24s %s vis%d z%2d  %7.1f %7.1f  x%.2f y%.2f grp %08x", LW(o + 8), name,
                    type == 1 ? "text  " : type == 2 ? "bitmap" : "other ", (s8)LB(o + 41), (s8)LB(o + 42), fl(o + 48),
                    fl(o + 52), fl(o + 56), fl(o + 60), LW(o + 12));
            if (type == 1)
                fprintf(f, " font %08x max %u fmt %02x col %08x lang %u \"%s\"", LW(o + 80), LW(o + 84), LW(o + 88),
                        LW(o + 92), LW(o + 96), pc_str(o + 100).c_str());
            else if (type == 2)
                fprintf(f, " tex %08x col %08x", LW(o + 80), LW(o + 88));
            fprintf(f, " @%08x\n", o);
        }
    }
}

static u32 find_screen(u32 project, u32 hash)
{
    u32 sl = project + 12;
    for (u32 s = LW(sl); s && s != sl; s = LW(s))
        if (LW(s + 8) == hash) return s;
    return 0;
}

static u32 find_object(u32 screen, u32 hash, int type = 0)
{
    u32 ol = screen + 32;
    for (u32 o = LW(ol); o && o != ol; o = LW(o))
        if (LW(o + 8) == hash && (!type || (s8)LB(o + 40) == type)) return o;
    return 0;
}

// ---- Extras > No Black Bars, Logo on Replays (the user, 2026-12-21, release issue 14) ----------------------------------------
// The film bars are bitmaps of the race's Flailer project (INGAMEB), all with one texture, LETTERBOX (0x08286805), each pair with
// a thin line at its edge (two textures, 80 wide and over; a popup's own lines have the same textures and are 60 to 70). Nothing
// is hidden in the game: the object's strip is only not drawn (HOOK_Render__12FlailerStripP5eView asks here), so the switch works
// at once and Photo Mode, which hides and gives back the replay's bars itself, does not see it. eView's own letterbox
// (DisplayLetterBoxes, HUD feature 0x2000) is never turned on by the retail game. The screens with bars:
//   0xddce04a3  a replay with its controls hidden (ReplayScreen::JoyHandler, its event 107): the one Replays is about
//   0x49c15518  before the start, the countdown, after the finish, the replay that follows; one player or both together
//   0xaccbfcb8, 0xaccbfcb9  the same for each half of a split screen
//   0xf1f1f8e5, 0xa8eb7af0, 0x6283be92  the HUD, whole and by halves: a ticket's and an arrest's (group 0x97f9252a)
//   0x887b4d37, 0xb5ecd7a0  the objective, You're the Cop's for two
//   0x1a64e903, 0x037f3133  the End Race menu, a race's question
//   0xcc28b8a9  the demos
// And 0x60befaed, the replay's controls: the bar above, behind the time line, goes with All; the panel under the keys stays.
static const u32 kReplayBars = 0xddce04a3, kReplayControls = 0x60befaed;
static const u32 kBarScreens[] = {0x49c15518, 0xaccbfcb8, 0xaccbfcb9, 0xf1f1f8e5, 0xa8eb7af0, 0x6283be92,
                                  0x887b4d37, 0xb5ecd7a0, 0x1a64e903, 0x037f3133, 0xcc28b8a9};
static bool on_screen(u32 object, u32 screen_hash)
{
    const u32 list = gp() - 22424;
    for (u32 p = LW(list); p && p != list; p = LW(p))
        if (const u32 s = find_screen(p, screen_hash))
            for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o))
                if (o == object) return true;
    return false;
}
bool pc_flailer_left_out(u32 o)
{
    if ((!g_cfg.no_black_bars && g_cfg.replay_logo) || !o || (s8)LB(o + 40) != 2) return false;
    const u32 texture = LW(o + 80);
    if (texture == 0xc9f75a5b || texture == 0xcc249df2)         // NFS_LOGO_ALPHA, NFS_LOGO_ALPHA_FR
        return !g_cfg.replay_logo && (on_screen(o, kReplayBars) || on_screen(o, kReplayControls));
    if (!g_cfg.no_black_bars) return false;
    const bool bar = texture == 0x08286805, line = (texture == 0x9d8cef61 || texture == 0xe5f201a7) && fl(o + 56) >= 80.0f;
    if (!bar && !line) return false;
    if (on_screen(o, kReplayBars)) return true;
    if (g_cfg.no_black_bars < 2) return false;
    for (u32 h : kBarScreens)
        if (on_screen(o, h)) return true;
    return fl(o + 52) < 240.0f && on_screen(o, kReplayControls);
}

static u32 find_project(u32 hash)
{
    u32 list = gp() - 22424;
    for (u32 p = LW(list); p && p != list; p = LW(p))
        if (LW(p + 8) == hash) return p;
    return 0;
}

static void list_append(u32 list, u32 node)
{
    u32 tail = LW(list + 4);
    SW(tail, node);
    SW(node + 4, tail);
    SW(node, list);
    SW(list + 4, node);
}

// a copy of an object chunk in `screen`; a text may get a longer string (max chars)
static u32 clone_object(u32 screen, u32 src, u32 max_chars = 0)
{
    bool text = (s8)LB(src + 40) == 1;
    u32 size = LW(src - 4);
    if (text && max_chars > LW(src + 84)) size = 100 + ((max_chars + 3) & ~3u);
    u32 o = galloc(size);
    u32 keep = LW(src - 4) < size ? LW(src - 4) : size;
    memcpy(host(o), host(src), keep);
    if (text && max_chars > LW(src + 84)) SW(o + 84, max_chars);
    SW(o + 44, 0);                          // no cached strip
    SB(o + 43, 5);
    list_append(screen + 32, o);
    SH(screen + 28, (u16)(LH(screen + 28) + 1));
    return o;
}

// The port's texts go through tr (pclang.h); each object's English is kept, so that a change of language can put them again.
// (a text of player 2's on a page both players share, the Keyboard page's rows: "P2 " and then the text. The text is
// translated, the mark stays as it is)
static std::string tr_label(const std::string &s) { return s.rfind("P2 ", 0) == 0 ? "P2 " + tr(s.substr(3)) : tr(s); }

static void set_text(u32 obj, const std::string &s)
{
    g_texts[obj] = s;
    pc_call(fn::SetString, obj, gstr(tr_label(s)));
}
static void blurb_text(u32 blurb, const std::string &s) { pc_call(fn::BlurbNewText, blurb, gstr(tr(s))); }
// a row's help line and whether only Select works on it, as the row is now (PcRow::blurb_if, select_only_if)
static std::string row_blurb(const PcRow &r) { return r.blurb_if ? r.blurb_if() : r.blurb; }
static bool row_select_only(const PcRow &r) { return r.select_only || (r.select_only_if && r.select_only_if()); }

// ---- pages ------------------------------------------------------------------------------
static std::vector<PcPage *> &pages()
{
    static std::vector<PcPage *> v;
    return v;
}

PcPage &pc_add_page(const char *name, const char *title)
{
    PcPage *p = new PcPage;
    p->name = name;
    p->title = title;
    pages().push_back(p);
    return *p;
}

PcPage *pc_find_page(const char *name)
{
    for (PcPage *p : pages())
        if (p->name == name) return p;
    return nullptr;
}
static void title_show(PcPage &pg)          // one given by pc_page_title, if it is long, a little narrower: to the hints' right end and no further
{
    constexpr float kMost = 460.0f;
    if (!pg.title_given) return set_text(pg.title_object, pg.title);
    set_fl(pg.title_object + 56, pg.title_scale);
    set_text(pg.title_object, pg.title);
    const float wide = (float)pc_call(fn::ObjectWidth, pg.title_object);
    if (wide > kMost) set_fl(pg.title_object + 56, pg.title_scale * kMost / wide);
    SB(pg.title_object + 43, 5);
}
void pc_page_title(const char *page, const std::string &title)
{
    PcPage *const pg = pc_find_page(page);
    if (!pg || pg->title == title) return;
    pg->title = title, pg->title_given = true;
    if (pg->title_object && find_project(FRONTB_PROJECT)) title_show(*pg);
}

static std::string g_controls_page, g_graphics_page, g_profiles_page;

void pc_profiles_page(const char *name) { g_profiles_page = name; }

void pc_options_pages(const char *controls, const char *graphics)
{
    g_controls_page = controls;
    g_graphics_page = graphics;
}

static u32 page_hash(PcPage &pg)
{
    if (!pg.hash) {
        std::string up = pg.name;
        for (char &ch : up) ch = ch == ' ' ? '_' : (char)toupper((unsigned char)ch);
        pg.hash = pc_hash(up.c_str());
    }
    return pg.hash;
}

static PcPage *page_by_hash(u32 hash)
{
    for (PcPage *p : pages())
        if (p->hash == hash) return p;
    return nullptr;
}

// The objects of a menu's row on its screen: MENUITEM_0 to MENUITEM_15, its text, and MI_0_MASK on, what is behind it. Asked for in every frame
static u32 row_name(const char *before, int k, const char *after, std::map<int, u32> &known)
{
    u32 &hash = known[k];
    if (!hash) hash = pc_hash((before + std::to_string(k) + after).c_str());
    return hash;
}
static u32 menuitem_hash(int k)
{
    static std::map<int, u32> known;
    return row_name("MENUITEM_", k, "", known);
}
static u32 mi_mask_hash(int k)
{
    static std::map<int, u32> known;
    return row_name("MI_", k, "_MASK", known);
}
static int menuitem_slot(u32 item)              // which of them it is, -1 none
{
    int k = 0;
    while (k < 16 && menuitem_hash(k) != item) k++;
    return k < 16 ? k : -1;
}

static const u32 AUDIO_SCREEN = 0xe116761c, SCROLL_UP_ARROW = 0xedf2e4ee, SCROLL_DOWN_ARROW = 0x20d73d01;
static const u32 BOTTOM_MASK = 0xaa5d7d3f;

// How a page's rows lie in the panel, in the 640 x 480 of the Options screen: as there, seven of them, or eleven small ones in the same place (PcPage::compact)
struct RowShape {
    int count;                                  // that are seen at once
    float step, mask;                           // from one to the next, and how much of that is the dark behind the text: a line is in the rest
    float letters, value;                       // the size of its name and of its value against the font's
    float value_down, arrow_down;               // where its value and the arrows beside that lie under the name's top
};
static const RowShape kRowsAsOptions = {7, 37, 27, 1, 1, 6, 8}, kRowsSmall = {11, 23.5f, 19, 0.72f, 0.85f, 0.5f, 2};
static const RowShape &shape_of(const PcPage &pg) { return pg.compact ? kRowsSmall : kRowsAsOptions; }
static u32 side_hash(int k, bool right)         // PcRow::beside's text in slot k, or before's
{
    return right ? pc_hash(("PC_BESIDE_" + std::to_string(k)).c_str()) : pc_hash(("PC_BEFORE_" + std::to_string(k)).c_str());
}

// A screen made as the Options one is, with n rows of its seven, gets small rows: what it has is moved and made smaller, and what it lacks is one more of the same
static void small_rows(u32 s, const PcPage &pg, int n)
{
    const RowShape &to = kRowsSmall;
    std::vector<u32> texts, masks, lines;
    for (int k = 1; k <= std::min(n, kRowsAsOptions.count); k++) {
        texts.push_back(find_object(s, menuitem_hash(k), 1)), masks.push_back(find_object(s, mi_mask_hash(k), 2));
        if (!texts.back() || !masks.back()) return;
    }
    if (texts.empty()) return;
    while ((int)texts.size() < n) {
        const size_t i = texts.size();
        const u32 text = clone_object(s, texts[(size_t)kRowsAsOptions.count - 1], 32), mask = clone_object(s, masks[(size_t)kRowsAsOptions.count - 1]);
        SW(text + 8, menuitem_hash((int)i + 1)), SW(mask + 8, mi_mask_hash((int)i + 1));
        SW(text + 96, 0);                       // (no text of the game's own table)
        set_text(text, i < pg.rows.size() ? pg.rows[i].label : "");
        texts.push_back(text), masks.push_back(mask);
    }
    // an object to its place: y, and how high it is against its own height
    const auto lay = [](u32 object, float y, float high) { set_fl(object + 52, y), set_fl(object + 60, high), SB(object + 43, 5); };
    const float kPicture = 16;                  // the masks' and the lines' own height
    const float top = fl(masks[0] + 52), text_down = fl(texts[0] + 52) - top + (to.mask - kRowsAsOptions.mask * to.letters) / 2;
    for (size_t i = 0; i < texts.size(); i++) {
        const float y = top + to.step * (float)i;
        lay(masks[i], y, to.mask / kPicture);
        lay(texts[i], y + text_down, to.letters);
        set_fl(texts[i] + 56, to.letters);
    }
    // a line under each row but the last, which has the panel's end there: that keeps its foot
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o))
        if ((s8)LB(o + 40) == 2 && LW(o + 8) == BOTTOM_MASK) lines.push_back(o);
    if (lines.empty()) return;
    std::sort(lines.begin(), lines.end(), [](u32 a, u32 b) { return fl(a + 52) < fl(b + 52); });
    const u32 end = lines.back();
    lines.pop_back();
    const float foot = fl(end + 52) + kPicture * fl(end + 60), end_top = top + to.step * (float)(n - 1) + to.mask;
    while (!lines.empty() && (int)lines.size() < n - 1) lines.push_back(clone_object(s, lines.front()));
    for (size_t i = 0; i < lines.size(); i++)
        lay(lines[i], (int)i < n - 1 ? top + to.step * (float)i + to.mask : -100, (to.step - to.mask) / kPicture);     // (more lines than rows: out of sight)
    lay(end, end_top, (foot - end_top) / kPicture);
}

// the screen of a page: the Options screen with the rows it needs, a value text per row
// and the Display screen's two arrows
// a screen of the port's: `from`'s head with a name of its own and no objects yet, hidden until the game shows it
static u32 add_screen(u32 project, u32 from, u32 hash)
{
    const u32 s = galloc(40);
    memcpy(host(s), host(from), 40);
    SW(s + 8, hash);
    SH(s + 28, 0);
    SH(s + 30, 1);
    SW(s + 32, s + 32);
    SW(s + 36, s + 32);
    list_append(project + 12, s);
    return s;
}

static void build_page(u32 project, PcPage &pg)
{
    u32 opt = find_screen(project, OPTIONS_SCREEN), dsp = find_screen(project, DISPLAY_SCREEN);
    if (!opt || !dsp || find_screen(project, page_hash(pg))) return;
    // The frontend is loaded anew after each race, and a page whose rows come and go may have few of them just then: parts for as many as ever.
    pg.slots = std::max(pg.slots, (int)pg.rows.size());
    const RowShape &shape = shape_of(pg);
    int n = std::min(pg.slots, shape.count);
    const u32 s = add_screen(project, opt, pg.hash);

    u32 item_hash[8], mask_hash[8];
    for (int k = 1; k <= 7; k++) {
        item_hash[k] = menuitem_hash(k);
        mask_hash[k] = pc_hash(("MI_" + std::to_string(k) + "_MASK").c_str());
    }
    u32 ol = opt + 32;
    for (u32 o = LW(ol); o && o != ol; o = LW(o)) {
        u32 h = LW(o + 8);
        int label = 0;                      // MENUITEM_k: the row's label, with room for 24 characters
        bool skip = false;
        for (int k = 1; k <= 7; k++) {
            if (h == item_hash[k] && (s8)LB(o + 40) == 1) label = k;
            if (k > n && (h == item_hash[k] || h == mask_hash[k])) skip = true;
        }
        // the thin bars between rows: only down to the last row
        if ((s8)LB(o + 40) == 2 && h == 0xaa5d7d3f && fl(o + 52) > 71.0f + 37.0f * (n - 1) + 30.0f) skip = true;
        if (skip) continue;
        bool title = (s8)LB(o + 40) == 1 && LW(o + 96) == 10005;       // "Options"
        // The help line (the one text here that holds 64 characters or more): the Options screen's holds 100, and the blurb
        // scrolls no further than its object holds, so every longer help of the port's stopped at its 100th letter (the user,
        // 2026-12-04: "it does not scroll past AMD"). As many as the blurb's own copy of the line has room for (+148 to +412).
        const bool help = !label && !title && (s8)LB(o + 40) == 1 && LW(o + 84) >= 64;
        u32 c = clone_object(s, o, label || title ? 32 : help ? 264 : 0);
        if (label) set_text(c, label <= (int)pg.rows.size() ? pg.rows[label - 1].label : "");
        if (title) pg.title_object = c, pg.title_scale = fl(c + 56), title_show(pg);
    }
    if (pg.compact) small_rows(s, pg, n);
    u32 value_src = find_object(dsp, 0x55cb09f2, 1);        // TRACKMAP: the value text of Track Map
    for (int k = 1; k <= n; k++) {
        u32 item = find_object(s, menuitem_hash(k), 1);
        if (!item) continue;
        u32 v = clone_object(s, value_src, 48);     // (room for a track with its direction and its laps)
        SW(v + 8, pc_hash(("PC_VALUE_" + std::to_string(k)).c_str()));
        SW(v + 12, LW(item + 12));          // the row's group
        set_fl(v + 48, 501.0f);
        set_fl(v + 52, fl(item + 52) + shape.value_down);
        if (shape.value != 1) set_fl(v + 56, shape.value), set_fl(v + 60, shape.value);
        SW(v + 96, 0);
        set_text(v, "");
        if (!pg.compact) continue;
        for (const bool right : {false, true}) {        // PcRow::before, which ends where the longest state begins; PcRow::beside, 10 from the window's end
            const u32 b = clone_object(s, v);
            SW(b + 8, side_hash(k, right));
            SW(b + 88, 1);                      // from its right end, where the value is centred (4)
            set_fl(b + 48, right ? 630.0f : 455.0f);
            set_text(b, "");
        }
    }
    for (u32 h : {0xd1cda594u, 0x9345e4a7u})               // LEFT_ARROW, RIGHT_ARROW
        if (u32 a = find_object(dsp, h, 2)) clone_object(s, a);
    if (pg.slots > kRowsAsOptions.count)
        if (u32 audio = find_screen(project, AUDIO_SCREEN))
            for (u32 h : {SCROLL_UP_ARROW, SCROLL_DOWN_ARROW})
                if (u32 a = find_object(audio, h, 2)) {
                    u32 c = clone_object(s, a);
                    SW(c + 88, LW(c + 88) | 0x80000000u);       // the list in Audio pulses its alpha; here it stays
                    // (it lies by the seventh row in Audio: here by the last one)
                    if (pg.compact && h == SCROLL_DOWN_ARROW) set_fl(c + 52, fl(c + 52) + shape.step * (float)(n - 1) - kRowsAsOptions.step * 6);
                }
    pc_call(fn::UpdateLanguageText, s);
}

static u32 value_object(u32 screen, int k)
{
    return find_object(screen, pc_hash(("PC_VALUE_" + std::to_string(k)).c_str()), 1);
}
static u32 side_object(u32 screen, int k, bool right) { return find_object(screen, side_hash(k, right), 1); }       // on a page of small rows; else 0

static float row_home(u32 obj);

// A page's Help: the list of LanguageIDs its FlailerScreenConfig gives (HOOK___17FlailerScreenList), up to eight and a 0, as the
// game's own screens have theirs. The pages had none, and Help did nothing on them. One list for all of them, as one is up at a
// time, with a line for each thing the page's rows take. The lines are the port's (HOOK_GetTranslatedString).
// A page with lines of its own there (PcPage::help) has them under numbers that the game's table of texts has not, and its words are found by them when the
// panel asks for its texts (HOOK_GetTranslatedString)
static const int kOwnHelpId = 801700;
static const u32 kOwnHelpMost = 12;
static const PcPage *g_own_help;                // the page whose lines they are now
static u32 page_help_list()
{
    static u32 list;
    if (!list) list = pc_keep(4 * (kOwnHelpMost + 1));
    return list;
}
static u32 own_help_text(int id)                // 0: no such line
{
    static const u32 kRoom = 128;
    static u32 texts;                           // each line has a place of its own: the panel keeps where its texts are
    const int i = id - kOwnHelpId;
    if (i < 0 || !g_own_help || i >= (int)std::min<size_t>(g_own_help->help.size(), kOwnHelpMost)) return 0;
    if (!texts) texts = pc_keep(kRoom * kOwnHelpMost);
    // first the button, by the characters the help's font has for them, which are the same in every language
    const std::string &line = g_own_help->help[(size_t)i];
    const size_t words = (size_t)(std::find_if(line.begin(), line.end(), [](char ch) { return (signed char)ch > ' '; }) - line.begin());
    snprintf((char *)host(texts + kRoom * (u32)i), kRoom, "%s%s", line.substr(0, words).c_str(), tr(line.substr(words)).c_str());
    return texts + kRoom * (u32)i;
}
static void page_help(const PcPage &pg)
{
    g_own_help = pg.help.empty() ? nullptr : &pg;
    if (g_own_help) {
        const u32 list = page_help_list(), n = std::min((u32)pg.help.size(), kOwnHelpMost);
        for (u32 i = 0; i <= n; i++) SW(list + 4 * i, i < n ? (u32)kOwnHelpId + i : 0);
        return;
    }
    bool change = false, open = false;
    for (const PcRow &r : pg.rows) (r.value && !row_select_only(r) ? change : open) = true;
    u32 at = page_help_list();
    const auto line = [&](int id) { SW(at, (u32)id), at += 4; };
    line(PC_HELP_ROW);
    if (change) line(PC_HELP_CHANGE);
    line(open ? PC_HELP_OPEN : PC_HELP_NEXT_VALUE);
    if (pg.name == g_profiles_page) line(PC_HELP_DELETE);
    if (!pg.hide_back) line(pg.on_back ? PC_HELP_EXIT : PC_HELP_BACK);
    SW(at, 0);
}

// A row whose name stands out (PcRow::bold). The menus' font has one weight: its letters are drawn wider at the same height, so that their strokes
// are heavier. The slot's text is another row's once the page scrolls, and has its own width again then
static void row_bold(u32 label, bool bold)
{
    auto it = g_label_wide.find(label);
    if (it == g_label_wide.end()) {
        if (!bold) return;
        it = g_label_wide.emplace(label, fl(label + 56)).first;
    }
    const float wide = it->second * (bold ? 1.3f : 1.0f);
    if (fl(label + 56) != wide) set_fl(label + 56, wide), SB(label + 43, 5);
}

// the values and the arrows of the page on screen
static void page_refresh(PcPage &pg)
{
    page_help(pg);
    u32 project = find_project(FRONTB_PROJECT);
    u32 s = project ? find_screen(project, pg.hash) : 0;
    if (!s) return;
    const RowShape &shape = shape_of(pg);
    const int total = (int)pg.rows.size(), slots = shape.count;
    const bool scrolls = total > slots;
    if (pg.top > total - slots) pg.top = total > slots ? total - slots : 0;
    for (int k = 1; k <= total && k <= slots; k++) {
        PcRow &r = pg.rows[(size_t)(pg.top + k - 1)];
        if (u32 label = find_object(s, menuitem_hash(k), 1)) set_text(label, r.label), row_bold(label, r.bold);
        if (u32 v = value_object(s, k)) {
            const std::string val = r.value ? r.value() : "";
            set_text(v, val);
            // a small row has room for 30 letters of it: a longer one's are narrower
            const float wide = shape.value * std::min(1.0f, 30.0f / std::max((float)val.size(), 1.0f));
            if (pg.compact && fl(v + 56) != wide) set_fl(v + 56, wide), SB(v + 43, 5);
            pc_call(fn::SetAlpha, v, r.disabled && r.disabled() ? 40 : 128);   // a greyed row's value goes dim with it
        }
        for (const bool right : {false, true})
            if (const u32 b = side_object(s, k, right)) {
                const auto &text = right ? r.beside : r.before;
                set_text(b, text ? text() : "");
                pc_call(fn::SetAlpha, b, r.disabled && r.disabled() ? 40 : 128);
            }
    }
    for (int k = total + 1; k <= slots; k++)
        for (u32 v : {value_object(s, k), side_object(s, k, false), side_object(s, k, true)}) if (v) set_text(v, "");
    if (u32 a = find_object(s, SCROLL_UP_ARROW, 2)) pc_call(fn::SetVisibility, a, scrolls && pg.top > 0 ? 1 : 0);
    if (u32 a = find_object(s, SCROLL_DOWN_ARROW, 2)) pc_call(fn::SetVisibility, a, scrolls && pg.top + slots < total ? 1 : 0);
    u32 la = find_object(s, 0xd1cda594, 2), ra = find_object(s, 0x9345e4a7, 2);
    const int at = pg.top + (int)pg.cur - 1;
    bool arrows = pg.cur >= 1 && at < total && pg.rows[(size_t)at].value && !row_select_only(pg.rows[(size_t)at]);
    u32 item = pg.cur ? find_object(s, menuitem_hash(pg.cur), 1) : 0;
    for (u32 a : {la, ra}) {
        if (!a) continue;
        if (arrows && item) set_fl(a + 52, row_home(item) + shape.arrow_down), SB(a + 43, 4);
        pc_call(fn::SetVisibility, a, arrows && item ? 1 : 0);
    }
}

static PcPage *g_current_page;
static u32 g_current_self;      // the page's tOptionsScreen object
// That page is the screen that is up. Its object is the live one (gp-16888, 0 with none) and is still the page's: its first word is
// its screen's hash. The address alone does not say it: the game's heap gives a page's place to the next screen of the same size,
// and Options, reached by Back from a page, stood there as that page. Delete then asked about the profile highlighted last, over
// Options, which has no answer for it (2026-12-26).
static bool page_live()
{
    return g_current_page && g_current_self && LW(gp() - 16888) == g_current_self && LW(g_current_self) == page_hash(*g_current_page);
}

// ---- a list that scrolls, as Audio's does --------------------------------------------------
// The game's own list (tScrollingMenuList) slides its rows to their new places in 0.5 s by a smoothstep (3u^2 - 2u^3: its Tick and
// SetDesiredTopLeftY) and pulses its two arrows' alpha by a sine (tfeSineWave: 0 to 128, 10 radians a second), as the value's two
// arrows pulse (tLeftRightArrowScroll, the same wave). At its ends it goes no further: the screen refuses the move (Display's
// Up on its first row, Down on its last; Audio's the same). The port's lists are seven slots whose texts change, so the same is
// shown with what they have: after a step the seven rows start a row away from their places and slide home, the one that comes in
// fading up. A step while they still slide goes on from where they are, as the game's list does (tMenuAnimElement::ApplyDeltaY). (The user, 2026-11-28: "the long pages as Audio: there is the game's own code for how a menu behaves"; his choice of
// the port's slots behaving as the game's list, as a page may have more rows than the game's menu takes, MENUITEM_0..15.)
static std::map<u32, float> g_row_home;     // a row's text or value: its own Y on the screen
static float g_slide;                       // rows: where the texts are from home now, in rows; 0 at rest
static double g_slide_from;                 // when the slide began, seconds
static float g_slide_way;                   // where they were from home then
static u32 g_list_round;                    // how often a list went round to its other end: its rows are put there, they do not go there
static const float kRowStep = 37.0f;        // between two rows of the Options screen
static const double kSlideSeconds = 0.5;

static void g_row_home_clear() { g_row_home.clear(); }

// The menus' time: the game's own real time (RealTimer, gp-19608, 4000 a second), which goes by the steps, so that what moves by it goes
// as far in each. By the computer's clock the way of a step was as uneven as the steps come, and above 60 pictures a second, which the
// renderer shows evenly between them, a list was seen to jerk (the user, 2026-12-29).
static double menu_seconds()
{
    static u32 last;
    static double seconds;
    const u32 now = LW(gp() - 19608);
    if (const s32 went = (s32)(now - last); went > 0) seconds += went * 0.00025;
    last = now;
    return seconds;
}

static float row_home(u32 obj)
{
    auto it = g_row_home.find(obj);
    if (it == g_row_home.end()) it = g_row_home.emplace(obj, fl(obj + 52)).first;
    return it->second;
}

// No pulse while a list scrolls. The pulse (tHighlightAnimation, OptionsScreenBase +28: a copy of the row's text, the object
// ANIMATING_MENUITEM, swells 1 -> 2 and fades 128 -> 0 in 0.5 s, from the row's text where it is, and again every 4 s; a new row
// starts it at once) is an object of its own, outside the list's clip and the port's fade of the row that comes in: the row
// coming up under the window was seen pulsing before it was in (the user, 2026-11-28: "the highlight's animation stayed; take it
// off where a list scrolls"). For the 0.5 s of a scroll, the port's lists' slide and the game's list's (Audio, HUD), the pulse's
// clock is held at its end (Animate draws nothing past 0.5 s and starts the next after 4) and the copy is put out; the next
// pulse comes 3.5 s after the scroll. The screen up is the one at gp-16888 (a tOptionsScreen, an AudioOptionsScreen, a
// tDisplayOptionsScreen: all OptionsScreenBase).
static const u32 ANIMATING_MENUITEM = 0xab671c9a;
static double g_pulse_quiet_until;          // menu_seconds()
static void pulse_quiet_apply()
{
    if (menu_seconds() >= g_pulse_quiet_until) return;
    const u32 live = LW(gp() - 16888), hash = live ? LW(live) : 0;
    const u32 project = hash ? find_project(FRONTB_PROJECT) : 0, s = project ? find_screen(project, hash) : 0;
    if (!s) return;
    SW(live + 28 + 8, LW(gp() - 19608) - 2000);             // its timer: RealTimeNow (4000 a second) less the pulse's 0.5 s
    if (u32 o = find_object(s, ANIMATING_MENUITEM, 1)) pc_call(fn::SetAlpha, o, 0);
}
static void pulse_quiet_start()
{
    g_pulse_quiet_until = menu_seconds() + 0.5;
    pulse_quiet_apply();
}

// the list on the screen stepped so many rows (more than one over greyed ones): down, and the rows come up from below
static void slide_start(bool down, int rows = 1)
{
    g_slide_way = g_slide = std::clamp(g_slide + (float)(down ? rows : -rows), -7.0f, 7.0f);
    g_slide_from = menu_seconds();
    pulse_quiet_start();
}

// What each thing of a list shows, told to the renderer (native_hud_shows): a slot's texts are its row's, and the row is the same one in the
// slot above it in the next step. By the slot alone a text was taken for the last one moved, if it had as many letters, and was seen on its way
// between the two rows, while its neighbours were not. Each frame, when the rows are where they are drawn (after list_frame).
static int options_top();
static void list_names()
{
    const u32 live = LW(gp() - 16888), id = live ? LW(live) : 0;
    const PcPage *pg = id ? page_by_hash(id) : nullptr;
    const u32 project = pg || id == OPTIONS_SCREEN ? find_project(FRONTB_PROJECT) : 0, screen = project ? find_screen(project, id) : 0;
    if (!screen) return;
    const bool values = pg != nullptr;
    const int slots = pg ? shape_of(*pg).count : 7, top = pg ? pg->top : options_top(), lit = pg ? (int)pg->cur : 0;      // top: the first row, from 0
    const auto name = [&](u32 what, u32 n) { return (((id * 16777619u ^ what) * 16777619u ^ n) * 16777619u ^ g_list_round) * 16777619u; };
    for (int k = 1; k <= slots; k++) {
        if (const u32 o = find_object(screen, menuitem_hash(k), 1)) native_hud_shows(o, name(1, (u32)(top + k)));
        if (const u32 v = values ? value_object(screen, k) : 0) native_hud_shows(v, name(2, (u32)(top + k)));
        for (u32 i = 0; i < 2 && values; i++)
            if (const u32 b = side_object(screen, k, i != 0)) native_hud_shows(b, name(3 + i, (u32)(top + k)));
    }
    if (values)                                         // the value's two arrows stand by the highlighted slot
        for (u32 h : {0xd1cda594u, 0x9345e4a7u})
            if (const u32 a = find_object(screen, h, 2)) native_hud_shows(a, name(h, (u32)lit));
}

// The highlight's pulse is one text for all the rows of a screen: each time it starts it is another thing, not the last one moved.
void HOOK_Animate__19tHighlightAnimation(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 pulse = c.r[4].w[0];
    orig(c);
    if (const u32 text = pc_call(0x143d50, LW(pulse), LW(pulse + 12), 1)) native_hud_shows(text, LW(pulse + 8));        // FindFlailerObject; its timer
}

// each frame of the frontend: the rows of the screen that is up to where the slide has them, and its arrows' pulse
static void grid_typed_frame();
static void page_gray(PcPage &pg, bool all);
static bool options_finger_step(bool down, u32 self);
static u32 menu_now();
static bool menu_row_usable(u32 menu, int row);

// A long list a row on under a finger (list_frame): the highlight to the slot its row is in now, `slot` (1..7; 0 or 8, gone past an
// edge), from `cur`. True when the highlight went (its row kept it: no new help line; or a divider at the edge passed over, the
// row's own help line by its highlight); false when it stays on its slot, a new row under it. FlailerMenu::SetActiveMenuItem
// (0x16a3a8) as the game's own step: the screen's highlight message (4) with no sound; g_riding keeps the help line as it is.
static bool g_riding;
static bool ride_highlight(int slot, int cur)
{
    const u32 menu = menu_now();
    if (!menu) return false;
    const bool kept = slot >= 1 && slot <= 7;
    int to = std::clamp(slot, 1, 7);
    const int inward = slot < 1 ? 1 : -1;
    while (to >= 1 && to <= 7 && !menu_row_usable(menu, to)) to += kept ? (to > cur ? -1 : 1) : inward;
    if (to < 1 || to > 7 || to == cur) return false;
    g_riding = kept;
    pc_call(0x16a3a8, menu, menuitem_hash(to));
    g_riding = false;
    return true;
}

static void list_frame()
{
    pulse_quiet_apply();                    // (after the screens' Tick: their pulse has been laid out for this frame)
    // the tOptionsScreen that is live (gp-16888) is a page's or the Options screen's own; its first word is its screen's hash
    const u32 live = LW(gp() - 16888), hash = live ? LW(live) : 0;
    PcPage *pg = hash ? page_by_hash(hash) : nullptr;
    u32 project = find_project(FRONTB_PROJECT), s = project && (pg || hash == OPTIONS_SCREEN) ? find_screen(project, hash) : 0;
    static u32 sliding;                     // the screen whose rows are away from home
    if (sliding && sliding != s) {          // it went while they were: home, for when it comes back
        for (int k = 1; k <= kRowsSmall.count; k++) {       // (as many as any screen has: one that it has not is found as nothing)
            for (u32 o : {find_object(sliding, menuitem_hash(k), 1), value_object(sliding, k), side_object(sliding, k, false), side_object(sliding, k, true)})
                if (o) pc_call_f(fn::SetY, o, row_home(o));
            if (u32 label = find_object(sliding, menuitem_hash(k), 1)) pc_call(fn::SetAlpha, label, 128);    // (the one coming in, whole)
        }
        sliding = 0;
        g_slide = 0;
    }
    if (!s) {
        g_slide = 0;
        // (no long list here: a finger's drag is the notches again. It was left on as a long list went, and every drag up or down
        // after Options was a distance nobody took: the track select's swipe did nothing, the user, 2026-12-16)
        window_finger_smooth(false);
        return;
    }
    const double now = menu_seconds();
    const int alpha = (int)(64.0 * (1.0 + sin(now * 10.0)));         // 0..128, as tfeSineWave(0, 128, 10)
    for (u32 h : {SCROLL_UP_ARROW, SCROLL_DOWN_ARROW})
        if (u32 a = find_object(s, h, 2)) pc_call(fn::SetAlpha, a, (u32)alpha);
    // and the two beside the highlighted row's value (the user, 2026-11-23: "arrows that blink, as on the game's screens")
    if (pg)
        for (u32 h : {0xd1cda594u, 0x9345e4a7u})           // LEFT_ARROW, RIGHT_ARROW
            if (u32 a = find_object(s, h, 2))
                if ((s8)LB(a + 41) == 1) pc_call(fn::SetAlpha, a, (u32)alpha);
    // (small rows are without the pulse: that is a copy of the row's text in the font's full size, twice as high as the row)
    const RowShape &shape = pg ? shape_of(*pg) : kRowsAsOptions;
    if (const u32 pulse = shape.letters < 1 ? find_object(s, ANIMATING_MENUITEM, 1) : 0) pc_call(fn::SetAlpha, pulse, 0);
    // A finger on a long list (a page of more than seven rows, the Options screen): the rows follow it as a phone's list does,
    // and let go moving they glide on and settle on a row (the user, 2026-12-16: "scroll as menus scroll on phones"). The seven
    // slots stand away from their places by the distance, a row's worth changing the rows they show (the slots' texts, as the
    // keys' step does); the highlight stays on its slot, the rows going under it. The slot that leaves and the one that comes
    // fade at the list's edges. At an end the list goes a little past and comes back.
    // The highlight rides with its row (the user, 2026-12-16, after the glide's snap: "the kinetic scroll does not fix the frame on
    // the menu's row"): a step moves it to the slot its row went to, and only a row that leaves the seven slots leaves it at the
    // edge, on the row coming in (ride_highlight). So the frame stays on the row the finger moves, and the glide ends with it on a row.
    static float drag;                      // rows the slots stand from their places (down +: the rows above coming in)
    static double drag_t;
    // (gp-16888 may still hold a screen that has gone: only the screen that is up)
    const bool long_list = g_slide == 0 && hash == pc_screen_hash() && ((pg && !pg->compact && pg->rows.size() > 7) || (!pg && hash == OPTIONS_SCREEN));
    window_finger_smooth(long_list);
    float dy = 0;
    bool active = false;
    const bool took = long_list && window_finger_take(dy, active);
    if (!long_list) drag = 0;
    if (long_list && (took || drag != 0)) {
        const float dt = std::clamp((float)(now - drag_t), 0.0f, 0.1f);
        const int total = pg ? (int)pg->rows.size() : 0;
        const auto step = [&](bool down) -> bool {
            if (!pg) return options_finger_step(down, live);
            if (down ? pg->top + 7 >= total : pg->top <= 0) return false;
            const int row = pg->top + (int)pg->cur - 1;         // the highlighted row's, before the step
            pg->top += down ? 1 : -1;
            page_refresh(*pg);
            page_gray(*pg, false);
            if (pg->cur >= 1 && ride_highlight(row - pg->top + 1, (int)pg->cur)) return true;
            const int at = pg->top + (int)pg->cur - 1;
            if (pg->cur >= 1 && at < total) {
                blurb_text(live + 100, row_blurb(pg->rows[(size_t)at]));
                pc_call(fn::BlurbAnimate, live + 100);
            }
            return true;
        };
        drag += dy * (480.0f / kRowStep);  // the window's height is Flailer's 480 lines, a row 37 of them
        bool end = false;
        while (drag >= 0.5f)
            if (step(false)) drag -= 1.0f;
            else { end = true; break; }
        while (drag <= -0.5f)
            if (step(true)) drag += 1.0f;
            else { end = true; break; }
        if (end || (drag > 0 && (pg ? pg->top == 0 : !options_finger_step(false, 0))) ||
            (drag < 0 && (pg ? pg->top + 7 >= total : !options_finger_step(true, 0))))
            drag = std::clamp(drag, -0.35f, 0.35f);            // past an end: a little, no further
        if (!active) {                      // let go: to the nearest row
            drag *= expf(-14.0f * dt);
            if (fabsf(drag) < 0.01f) drag = 0;
        }
        pulse_quiet_start();
        sliding = drag != 0 ? s : 0;
        for (int k = 1; k <= 7; k++) {
            const float p = (float)k + drag;
            const float f = std::clamp(std::min((p - 0.5f) / 0.5f, (7.5f - p) / 0.5f), 0.0f, 1.0f);
            const PcRow *r = pg && pg->top + k - 1 < total ? &pg->rows[(size_t)(pg->top + k - 1)] : nullptr;
            const int full = r && r->disabled && r->disabled() ? 40 : 128;
            if (u32 o = find_object(s, menuitem_hash(k), 1)) {
                pc_call_f(fn::SetY, o, row_home(o) + drag * kRowStep);
                pc_call(fn::SetAlpha, o, (u32)(128 * f));
            }
            for (u32 v : {pg ? value_object(s, k) : 0, pg ? side_object(s, k, false) : 0, pg ? side_object(s, k, true) : 0})
                if (v) {
                    pc_call_f(fn::SetY, v, row_home(v) + drag * kRowStep);
                    pc_call(fn::SetAlpha, v, (u32)(full * f));
                }
        }
        // the value's two arrows with their row (page_refresh puts them at its place at rest)
        if (const u32 item = pg && pg->cur ? find_object(s, menuitem_hash((int)pg->cur), 1) : 0)
            for (u32 h : {0xd1cda594u, 0x9345e4a7u})       // LEFT_ARROW, RIGHT_ARROW
                if (u32 a = find_object(s, h, 2))
                    if ((s8)LB(a + 41) == 1) set_fl(a + 52, row_home(item) + 8.0f + drag * kRowStep), SB(a + 43, 4);
        drag_t = now;
        return;
    }
    drag_t = now;
    if (g_slide == 0) return;
    float t = (float)((now - g_slide_from) / kSlideSeconds);
    if (t >= 1) t = 1;
    const float left = 1 - t * t * (3 - 2 * t);         // the way still to go: the game's smoothstep
    g_slide = t >= 1 ? 0 : left * g_slide_way;
    sliding = g_slide != 0 ? s : 0;
    const int slots = shape.count;
    static u32 faded;                                   // the slots whose texts are not whole now
    for (int k = 1; k <= slots; k++) {
        u32 objs[4] = {find_object(s, menuitem_hash(k), 1), pg ? value_object(s, k) : 0, pg ? side_object(s, k, false) : 0, pg ? side_object(s, k, true) : 0};
        for (u32 o : objs) {
            if (!o) continue;
            pc_call_f(fn::SetY, o, row_home(o) + g_slide * shape.step);   // not the field alone: the text is laid out again only when told
        }
        // The row that comes in is not seen before it is in: Audio's list clips its rows to its window (ClipPoly), so the row it
        // scrolls to comes out from under the window's edge. Here it is the slot's text that comes from a row away, outside the
        // list, already highlighted: it showed below (above) the list before the list had moved, "the next row highlighted before
        // the list has scrolled" (the user, 2026-11-28). Its label and its value come up with the slide, as the clip lets it in: by how
        // far past the first or the last place it still is.
        const float p = (float)k + g_slide, f = std::clamp(std::min(p, (float)slots + 1 - p), 0.0f, 1.0f);
        if (f >= 1 && !(faded >> k & 1)) continue;
        faded = f < 1 ? faded | 1u << k : faded & ~(1u << k);
        const PcRow *r = pg && pg->top + k - 1 < (int)pg->rows.size() ? &pg->rows[(size_t)(pg->top + k - 1)] : nullptr;
        const int full = r && r->disabled && r->disabled() ? 40 : 128;
        for (u32 o : {objs[1], objs[2], objs[3]}) if (o) pc_call(fn::SetAlpha, o, (u32)((float)full * f));
        if (objs[0]) pc_call(fn::SetAlpha, objs[0], (u32)(128 * f));
    }
}

// The slots' states as GrayMenuItem takes them: 1 as usual, 0 greyed (a row that is disabled now), 2 hidden (no row). Told to the game only
// when one changes: a row can go grey or come back by what another row was set to.
// The rest of a slot than its texts, there or not: the row's dark cover and the thin line under it.
static void slot_parts(u32 screen, int k, bool there)
{
    if (const u32 cover = find_object(screen, pc_hash(("MI_" + std::to_string(k) + "_MASK").c_str()), 2)) pc_call(fn::SetVisibility, cover, there ? 1 : 0);
    for (u32 o = LW(screen + 32); o && o != screen + 32; o = LW(o))         // BOTTOM_MASK: 28 below its row's text, give or take one
        if ((s8)LB(o + 40) == 2 && LW(o + 8) == 0xaa5d7d3f && std::fabs(fl(o + 52) - (71.0f + 37.0f * (float)(k - 1) + 28.0f)) < 10.0f) pc_call(fn::SetVisibility, o, there ? 1 : 0);
}

static void page_gray(PcPage &pg, bool all)
{
    static u32 last_hash;
    static int last[16];                        // (by the row's number, of which the game knows 15)
    const u32 hash = page_hash(pg);
    if (hash != last_hash) all = true;
    last_hash = hash;
    const int total = (int)pg.rows.size();
    const u32 project = pg.on_change ? find_project(FRONTB_PROJECT) : 0, screen = project ? find_screen(project, hash) : 0;
    for (int k = 1; k <= shape_of(pg).count; k++) {
        int mode = 2;
        if (k <= total) {
            const PcRow &r = pg.rows[(size_t)(pg.top + k - 1 < total ? pg.top + k - 1 : total - 1)];
            mode = r.disabled && r.disabled() ? 0 : 1;
        }
        if (!all && last[k] == mode) continue;
        last[k] = mode;
        pc_call(fn::GrayMenuItem, menuitem_hash(k), (u32)mode, hash);
        if (screen) slot_parts(screen, k, mode != 2);
    }
}

static std::vector<std::function<void()>> g_frame_fns;
void pc_on_frame(std::function<void()> fn) { g_frame_fns.push_back(std::move(fn)); }

void pc_set_blurb(const std::string &text)
{
    if (!page_live()) return;               // (the screen object is freed when the screen goes)
    blurb_text(g_current_self + 100, text);
    pc_call(fn::BlurbAnimate, g_current_self + 100);
}

void pc_refresh_page()
{
    if (page_live()) page_refresh(*g_current_page);
}

// A screen's name as the game is given it, kept for good. ChangeToScreen (0x14cc78: FlailerScreenList's, 0x16c4c0) first takes
// away the screen that is up and only then looks for the new one by the name, and the going screen's last messages come
// through the port's hooks, which make strings of their own (gstr: sixteen slots, used round and round). From the wheels'
// Controller screen, whose hook makes more than sixteen for a message, the name was something else by the time it was looked
// for: no screen was found and none was up, the black screen of 2026-11-24 ("Settings", then "Calibration", four builds). The
// game's own calls give names that lie in its data.
static u32 screen_name_kept(const std::string &name)
{
    static std::map<std::string, u32> kept;
    u32 &p = kept[name];
    if (!p) {
        p = pc_keep((u32)name.size() + 1);
        memcpy(host(p), name.c_str(), name.size() + 1);
    }
    return p;
}

// Leaving a list screen by its row slides its rows out first, as the game's list screens do (OptionsScreenBase: a
// tExitScreenAnimation in its +92, which takes every message of the screen while it lasts, slides the rows' groups out to x 650,
// row i in 0.05 (i + 1) s, with the bar under the highlighted row, MI_UNDERSCORE's group, leaving with the last; then it changes
// the screen itself: 0x2490d8, its HandleMessages 0x249128). So from the Options screen and from the port's pages (tOptionsScreen
// objects, the live one at gp-16888) a page opens by that slide; elsewhere at once, as before. (The user, 2026-11-28: the game's
// screens have their rows slide out and come back to the last row; the port's had only the slide in.)
static void exit_slide_group(u32 e, u32 group, u32 master, float from, float to, float seconds)
{
    Ctx &c = *g_pc_ctx;
    Ctx saved = c;
    c.r[4].d[0] = sx32(e);
    c.r[5].d[0] = sx32(group);
    c.r[6].d[0] = sx32(master);
    c.f[12].f = from;
    c.f[13].f = to;
    c.f[14].f = seconds;
    c.r[29].d[0] -= 0x200;
    ps2_call(c, 0x248c60);                  // tSlideAnimation::AddGroup
    c = saved;
}
static float object_left(u32 screen, u32 object)
{
    Ctx &c = *g_pc_ctx;
    Ctx saved = c;
    c.r[4].d[0] = sx32(screen);
    c.r[5].d[0] = sx32(object);
    c.r[29].d[0] -= 0x200;
    ps2_call(c, 0x144140);                  // FlailerGetTopLeftX
    const float x = c.f[0].f;
    c = saved;
    return x;
}

void pc_open_page(const char *name)
{
    const u32 live = g_pc_ctx ? LW(gp() - 16888) : 0, hash = live ? LW(live) : 0;
    // (the live object only while its screen is the one up: gp-16888 may still hold one that has gone)
    if (live && hash == pc_screen_hash() && (hash == OPTIONS_SCREEN || page_by_hash(hash)) && !LW(live + 92)) {
        if (const u32 e = pc_call(fn::bMalloc, 28, NAME_STRING, 0, 16)) {     // freed with the screen, as the game's own
            pc_call(0x2490d8, e, hash, screen_name_kept(name), 1);
            float total;
            memcpy(&total, host(e + 16), 4);
            exit_slide_group(e, 0x97bf4b25, 0x32c91dae, object_left(hash, 0x32c91dae), 650.0f, total);    // MI_UNDERSCORE
            SW(live + 92, e);
            return;
        }
    }
    pc_call(fn::ChangeToScreen, screen_name_kept(name), 1);
}

// The game's own way of starting several screens deep (LaunchFrontendMenus, 0x16f950): the names of the screens on the way are
// pushed onto the list's stack of screens to go back to (FlailerScreenList, gp-21324: 12 names of 32 bytes from +0, their count at
// +384; PushScreenOntoStack, 0x16c760, copies a name in), and the last screen alone is shown, without a push of its own.
void pc_open_page_under(const std::vector<std::string> &under, const char *name)
{
    const u32 list = LW(gp() - 21324);
    if (!list) return;
    for (const std::string &s : under)
        if (LW(list + 384) < 12 && s.size() < 32) pc_call(0x16c760, list, gstr(s));
    pc_call(fn::ChangeToScreen, screen_name_kept(name), 0);
}

int pc_page_row(const char *name)
{
    PcPage *pg = g_current_page;
    if (!page_live() || pg->name != name || pg->cur < 1) return -1;
    const int row = pg->top + (int)pg->cur - 1;
    return row < (int)pg->rows.size() ? row : -1;
}

// ---- a question with Yes and No ------------------------------------------------------------------------
// FlailerScreenList::SummonPopup (0x16cd68) with a PopupConfig as MemcardPrompter::DisplayYesNoMessage (0x245f60) fills it: two buttons,
// the screen that is up as the parent, the window's screen, a parameter for each button. The answer comes to the parent's callback as
// message 21 with the parameter at +8 of its data (tPopupMenu::Dismiss, 0x16b9c0): page_event hands it on.
// The window is the game's own question (FRONTB's POPUP, 0x037f3133, in the layers over every menu), copied into a screen of the port's: in
// the middle of the picture, as high as its text, and the screen that asked stays in sight under it, as dark as under Help. Until issue
// 133 (2026-12-31) it was the memory card's window (0x0ce3f7ce), which has a black sheet of its own for an empty screen, stands above
// the middle and to the right of it, and whose layers are the menus' own, so that the page's objects had to be hidden.
static std::function<void(bool)> g_answer;
static bool g_asking;
// A row being edited (pc_row_edit: the wheel's rotation, digit by digit; the user, 2026-11-24, "the field must take a gamepad's
// input too"). While it lasts every button of the menu is the editing's, a gamepad's as the keyboard's: the function gets the
// message (1 Select, 6 Left, 7 Right, 8 Up, 9 Down, 17 Back) and says whether the editing goes on.
static std::function<bool(int)> g_row_edit;
void pc_row_edit(std::function<bool(int msg)> fn) { g_row_edit = std::move(fn); }
bool pc_row_editing() { return (bool)g_row_edit; }

// The window's parts, made anew each time FRONTB loads (add_question_window, with the port's pages)
static struct {
    u32 bar, red_line, panel, foot, title, yes, no, lines[8];
} g_question;
static const u32 kQuestionScreen = 0xbbe2ef49;           // "PC_QUESTION"

static void add_question_window(u32 project)
{
    const u32 from = find_screen(project, 0x037f3133);
    if (!from || find_screen(project, kQuestionScreen)) return;
    const u32 s = add_screen(project, from, kQuestionScreen);
    g_question = {};
    const auto colours = [](u32 o, u32 left, u32 right) { SW(o + 88, left), SW(o + 92, right), SW(o + 96, right), SW(o + 100, left); };
    for (u32 o = LW(from + 32); o && o != from + 32; o = LW(o)) {
        const u32 name = LW(o + 8);
        if ((s8)LB(o + 40) == 1) {
            if (name == 0x30f5098a) {               // POPUP_LINE_1. The lines have no name and no group, by which the game breaks a text into three of 25 letters
                for (int i = 0; i < 8; i++) {
                    const u32 line = g_question.lines[i] = clone_object(s, o, 96);
                    SW(line + 8, 0), SW(line + 12, 0);
                }
            } else if (LW(o + 12) != 0x5d6dd123) {
                const u32 text = clone_object(s, o, 64);
                if (name == 0x85eda094) g_question.title = text;
                if (name == 0xe0105663) g_question.yes = text;
                if (name == 0xe0105664) g_question.no = text;
            }
            continue;
        }
        const u32 part = clone_object(s, o), texture = LW(o + 80);
        if (name == 0xfac6d50e) colours(part, 0xb4000000, 0xff000000);              // BACKGROUND_FADE, by HELP_GRAY_BACKGROUND
        else if (name == 0x03c790bb) g_question.bar = part;                         // TOPBG
        else if (name == 0xdb1b1859) g_question.foot = part;                        // SELECTLAP_LOWERBAR
        else if (texture == 0x9d8cef61) g_question.red_line = part;
        else if (texture == kWhite16)               // the panel: nearly black (the user, 2026-12-31; the game's is a thin grey, 0x50808080 to 0x28808080)
            g_question.panel = part, colours(part, 0xc80f0f0f, 0xc80f0f0f);        // and dense: a menu's large letters do not show through the words
    }
}

// a text in one line, narrower if it is longer than its place
static void question_text(u32 o, const std::string &text, float scale, float most)
{
    set_fl(o + 56, scale);
    pc_call(fn::SetString, o, gstr(text));
    const float wide = (float)pc_call(fn::ObjectWidth, o);
    if (wide > most) set_fl(o + 56, scale * most / wide);
    SB(o + 43, 5);
}

// The text in as many lines as it takes, and the window for them, about the middle of the 640 x 480. The distances between its parts are the disc's.
static void question_place(const std::string &text, bool one)
{
    constexpr float kLeft = 40, kLine = 25, kTextWide = 510;
    const u32 ruler = g_question.lines[0];
    std::vector<std::string> lines(1);
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(' ', at), text.size());
        const std::string word = text.substr(at, end - at), longer = lines.back().empty() ? word : lines.back() + " " + word;
        pc_call(fn::SetString, ruler, gstr(longer));
        if (lines.back().empty() || (float)pc_call(fn::ObjectWidth, ruler) <= kTextWide) lines.back() = longer;
        else lines.push_back(word);
        at = end + 1;
    }
    const float count = (float)std::min<size_t>(lines.size(), 8);
    const float buttons = 59 + kLine * count + 20, high = buttons + 48, top = std::round(240 - high / 2);
    const auto put = [](u32 o, float x, float y) { set_fl(o + 48, x), set_fl(o + 52, y), SB(o + 43, 5); };
    for (int i = 0; i < 8; i++) {
        put(g_question.lines[i], 320, top + 59 + kLine * (float)i);
        pc_call(fn::SetString, g_question.lines[i], gstr(i < (int)lines.size() ? lines[(size_t)i] : ""));
    }
    put(g_question.bar, kLeft, top);
    put(g_question.red_line, kLeft, top + 36);
    put(g_question.foot, kLeft, top + high - 5);
    put(g_question.title, kLeft + 20, top - 1);
    put(g_question.panel, kLeft, top);              // (from the top, not from under the bar as the game's: the bar is see-through as well)
    set_fl(g_question.panel + 56, 560.0f / 16), set_fl(g_question.panel + 60, high / 16);
    put(g_question.yes, one ? 320.0f : 195.0f, top + buttons);
    put(g_question.no, 445, top + buttons);
    for (u32 o : {g_question.yes, g_question.no}) set_fl(o + 60, 0.75f);
}

bool pc_asking() { return g_asking; }

// the answer, from the screen the question stood over: message 21, the button's parameter at +8 of its data
static void ask_answer(u32 data)
{
    if (!g_asking) return;
    g_asking = false;
    auto answer = std::move(g_answer);
    g_answer = nullptr;
    if (answer) answer(LW(data + 8) == 1);
    pc_refresh_page();                      // its values as the answer left them
}

// A window of the game's over the page: a question with two buttons, or something to be read, with one
struct PopupWords {
    std::string title, text, yes, no;           // (a button without a word of ours has the game's Yes or No)
    bool one;
};
static void popup(const PopupWords &words, std::function<void(bool yes)> answer)
{
    const u32 list = LW(gp() - 21324), project = find_project(FRONTB_PROJECT);
    if (g_asking || !list || !project || !find_screen(project, kQuestionScreen)) return;
    const u32 cfg = pc_alloc(72);
    if (!cfg) return;
    const auto word = [](const std::string &ours, u32 id) {     // a button with no word of ours has the game's
        const u32 own = ours.empty() ? pc_call(0x21e560, id) : 0;           // GetTranslatedString: Yes 150103, No 150104
        return own ? pc_str(own) : tr(ours);
    };
    const auto label = [&words, yes = word(words.yes, 150103), no = word(words.no, 150104)] {
        question_text(g_question.title, tr(words.title), 1.0f, 520);
        question_text(g_question.yes, yes, 0.75f, words.one ? 480.0f : 230.0f);
        question_text(g_question.no, no, 0.75f, 230);
    };
    question_place(tr(words.text), words.one);
    label();                        // (now for the sizes, by which the highlight's flash goes)
    pc_call(fn::SetVisibility, g_question.no, words.one ? 0 : 1);
    SW(cfg + 0, words.one ? 1 : 2); // nButtons
    SW(cfg + 4, 3);                 // Flags: 1, Left and Right go from button to button; 2, Back leaves with CancelParam (tPopupMenu::HandleJoy, 0x16bac0)
    SW(cfg + 8, LW(list + 412));    // ParentScreen: the screen that is up
    SW(cfg + 12, kQuestionScreen);  // PopupScreenHash
    SW(cfg + 16, gstr(""));         // MessageString: the lines are the port's (question_place)
    SW(cfg + 32, 1);                // Button1Param
    SW(cfg + 36, 2);                // Button2Param
    SW(cfg + 44, 2);                // CancelParam
    SW(cfg + 48, 2);                // DismissParam
    SW(cfg + 52, words.one ? 0 : 1);    // StartButton: No has the highlight, or the only one there is
    SW(cfg + 56, (u32)-1);          // JoyPort: any
    g_answer = std::move(answer);
    g_asking = true;
    const bool up = (s32)pc_call(0x16cd68, list, cfg) >= 0;     // (the window has a copy of the config)
    pc_call(fn::bFree, cfg);
    if (!up) {                      // no popup free
        g_asking = false;
        g_answer = nullptr;
        return;
    }
    label();                        // SummonPopup put its config's LanguageIDs in their place, and it has none
}
void pc_ask(const std::string &title, const std::string &question, std::function<void(bool yes)> answer, const char *yes, const char *no)
{
    popup({title, question, yes ? yes : "", no ? no : "", false}, std::move(answer));
}
void pc_tell(const std::string &title, const std::string &text, std::function<void()> done, const char *ok)
{
    popup({title, text, ok ? ok : "OK", "", true}, [done](bool) { if (done) done(); });
}

void pc_ask_exit()
{
    pc_ask("Quit Game", "Leave the game?", [](bool yes) {
        if (yes) window_quit();
    }, "Quit Game", "Cancel");
}

static bool press_up_soon;

// the rows that are there show, the others go; and the Back at the bottom
static u32 back_text_hash();
static u32 g_grid_kb;
static void page_shape(PcPage &pg)
{
    const u32 hash = page_hash(pg);
    page_gray(pg, true);
    u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, hash) : 0;
    if (!s) return;
    for (const char *name : {"PC_BACK_ICON", "PC_BACK_TEXT"})
        if (u32 o = find_object(s, pc_hash(name), 1)) pc_call(fn::SetVisibility, o, pg.hide_back ? 0 : 1);
    if (u32 o = find_object(s, back_text_hash(), 1)) set_text(o, pg.back_text.empty() ? "Back" : pg.back_text);
}

// every frame: the page with the row being edited is gone, and the editing with it
static void row_edit_frame()
{
    if (!page_live()) g_row_edit = nullptr;
}

void pc_reshape_page()
{
    if (!page_live()) return;
    page_shape(*g_current_page);
    page_refresh(*g_current_page);
    // the highlight was on a row that went: the game's own move takes it to the last that is there
    if (g_current_page->cur > g_current_page->rows.size()) press_up_soon = true;
}

// a screen message for a page's tOptionsScreen: returns true when it was dealt with
// ---- a name typed on a page: the keyboard, or the game's letter grid ------------------------------------------
// The grid is tKeyboard, which the Player Names screen (NameEntry) owns; it finds everything it shows by hash on the screen it is
// given: the group 0x670b6fdd (the panel, its heading, 46 keys, the key's highlight), the seven places of the name being typed
// (P1C1..7, group 0x7b95e55c), the bar under the place being typed (0xc01086b5) and the name's own text (P1NAME). Those are copied to
// the profiles' page when the frontend loads, hidden; a tKeyboard made for the page's hash then works there as on its own screen.
// Its own name is 7 characters. A profile's is 15, so here tKeyboard keeps the grid, its cursor and its two sets of letters, and the
// name is the port's: 15 places (PC_NAME_1.., copies of P1C1 a little closer than the game's 20), the letter at the cursor in the
// game's colour for it, the game's bar under it, pulsed by tKeyboard::Tick as ever. Select on the grid is taken before tKeyboard sees
// it: the key under its cursor (GetChar; ')' is its Done key, '(' its Backspace) goes into the port's name. With the keyboard the grid
// stays hidden and the keys type; the arrows, Home and End move the cursor, Backspace and Delete take a letter.
static const u32 NAME_SCREEN = 0x617a4e0a, GRID_GROUP = 0x670b6fdd, GRID_NAME_GROUP = 0x7b95e55c, GRID_BAR = 0xc01086b5,
                 GRID_NAME = 0x71450a81, GRID_ANCHOR = 0x35b2f256, GRID_PLACE_1 = 0x001a9f14, GRID_PLACE_2P = 0x001aa355;
static const int kNamePlaces = 15;
static const float kNameX = 285.0f, kNameStep = 15.0f;
static u32 g_grid_self;
static bool g_name_armed;                   // the Player Names screen has its grid up, or its name typed
static void name_typing_watch();
static bool g_grid_typed;                   // the keyboard types: the grid itself is not shown
static std::function<void(const std::string &)> g_grid_done;
static std::vector<u32> g_grid_covered;     // the rows' texts the grid stands on, hidden for it

// a name being typed: the text and where the next letter goes
struct NameEdit {
    std::string text;
    int cur = 0, max = kNamePlaces;
    // a key of window_text_next: a letter, 8 Backspace, 127 Delete, 1 left, 2 right, 3 Home, 4 End
    void key(int ch)
    {
        const int len = (int)text.size();
        if (ch == 8) {
            if (cur > 0) text.erase((size_t)--cur, 1);
        } else if (ch == 127) {
            if (cur < len) text.erase((size_t)cur, 1);
        } else if (ch == 1) {
            if (cur > 0) cur--;
        } else if (ch == 2) {
            if (cur < len) cur++;
        } else if (ch == 3) {
            cur = 0;
        } else if (ch == 4) {
            cur = len;
        } else if (ch >= 32 && ch < 127 && len < max && (ch != ' ' || cur > 0)) {
            text.insert((size_t)cur++, 1, (char)ch);
        }
    }
    std::string name() const
    {
        std::string t = text;
        while (!t.empty() && t.back() == ' ') t.pop_back();
        return t;
    }
};
static NameEdit g_edit;

static u32 name_place_hash(int i) { return pc_hash(("PC_NAME_" + std::to_string(i + 1)).c_str()); }

static void add_name_grid(u32 project, const std::string &page)
{
    PcPage *pg = pc_find_page(page.c_str());
    u32 s = pg ? find_screen(project, page_hash(*pg)) : 0, from = find_screen(project, NAME_SCREEN);
    if (!s || !from || find_object(s, GRID_ANCHOR, 2)) return;
    std::vector<u32> take;
    for (u32 o = LW(from + 32); o && o != from + 32; o = LW(o)) {
        const u32 h = LW(o + 8), g = LW(o + 12);
        if (g == GRID_GROUP || g == GRID_NAME_GROUP || h == GRID_BAR || h == GRID_NAME) take.push_back(o);
    }
    for (u32 o : take) SB(clone_object(s, o) + 41, 0);
    if (u32 place = find_object(from, GRID_PLACE_1, 1))
        for (int i = 0; i < kNamePlaces; i++) {
            u32 c = clone_object(s, place);
            SW(c + 8, name_place_hash(i));
            SW(c + 12, 0);                          // of no group: tKeyboard shows and hides its own seven
            set_fl(c + 48, kNameX + kNameStep * (float)i);
            SB(c + 41, 0);
        }
    // the game's own places, on the Player Names screen, as close as the port's
    for (u32 first : {GRID_PLACE_1, GRID_PLACE_2P})
        for (u32 i = 0; i < 7; i++)
            if (u32 o = find_object(from, first + i, 1)) set_fl(o + 48, kNameX + kNameStep * (float)i);
}

// the port's places and the bar as the name is now
// Where the typed name starts (pc_name_grid), 0: the places stay where they were put. Each letter stands after the one before by that
// one's own step in the font (its advance and the pair's kerning, as a line of text is laid out), not a place every 15: a digit is
// narrower than the place, and the name looked spaced out (the user's picture of the Russian disc, 2026-12-08: "7 8 7 7 9 9"). The
// places past the name follow by a digit's step each; the one after the last letter is where the cursor's bar goes.
static float g_name_from;
static float font_kerning(u32 font, u32 prev, u32 g);
static float name_letter_step(u32 o, u8 prev, u8 ch)
{
    const u32 font = pc_call(0x13fe18, LW(o + 80));            // FindFont(the place's font)
    const float scale = fl(o + 56) > 0 ? fl(o + 56) : 1.0f;
    const u32 glyph = font ? LW(font + 8 + ch * 4) : 0;
    if (!glyph) return kNameStep;
    float k = prev ? font_kerning(font, prev, glyph) * scale : 0.0f;
    if (std::fabs(k) > 20.0f) k = 0;
    return fl(glyph + 20) * scale + k;
}

static void name_show(u32 s, bool on)
{
    const int at = g_edit.cur < kNamePlaces ? g_edit.cur : kNamePlaces - 1;
    u32 lit = 0;
    float x = g_name_from;
    for (int i = 0; i < kNamePlaces; i++) {
        u32 o = find_object(s, name_place_hash(i), 1);
        if (!o) continue;
        const char ch[2] = {i < (int)g_edit.text.size() ? g_edit.text[(size_t)i] : (char)0, 0};
        if (g_name_from > 0) {
            set_fl(o + 48, x);
            x += name_letter_step(o, i > 0 && ch[0] ? (u8)g_edit.text[(size_t)i - 1] : 0, ch[0] ? (u8)ch[0] : (u8)'0');
        }
        pc_call(fn::SetString, o, gstr(ch));
        SW(o + 92, i == at ? 0x80004080u : 0x80808080u);     // tKeyboard::SyncEditWithDisplay's two colours: 128 64 0, and white
        SB(o + 43, 4);
        if ((LB(o + 41) != 0) != on) pc_call(fn::SetVisibility, o, on ? 1 : 0);
        if (i == at) lit = o;
    }
    u32 bar = find_object(s, GRID_BAR, 2);
    if (bar && lit && on) {
        set_fl(bar + 48, fl(lit + 48));
        SB(bar + 43, 4);
        pc_call_f(fn::SetY, bar, fl(lit + 52) + 22.0f);     // under the letter: its height and 2, as the game puts it
    }
}

static u32 grid_screen()
{
    PcPage *pg = g_current_page;
    u32 project = find_project(FRONTB_PROJECT);
    return project && pg ? find_screen(project, page_hash(*pg)) : 0;
}

static void grid_end(bool keep, bool call)
{
    const u32 kb = g_grid_kb;
    if (!kb) return;
    g_grid_kb = 0;
    const std::string name = keep ? g_edit.name() : std::string();
    if (g_grid_typed) window_text_end();
    g_grid_typed = false;
    pc_call(0x16d448, 0);                           // the screen's own Help again
    if (call) {
        pc_call(0x24c5d0, kb, 0, 0);                // tKeyboard::SetVisible(off)
        if (u32 s = grid_screen()) {
            name_show(s, false);
            if (u32 o = find_object(s, GRID_NAME, 1)) pc_call(fn::SetVisibility, o, 0);    // tKeyboard shows the name's text as it goes
        }
        for (u32 o : g_grid_covered) pc_call(fn::SetVisibility, o, 1);
    }
    pc_call(fn::bFree, kb);
    g_grid_covered.clear();
    auto done = std::move(g_grid_done);
    g_grid_done = nullptr;
    if (call && done) done(name);
}

// The grid is 140 high: under the rows for a row of the upper four, over them for one further down. The rows it stands on go.
static void grid_cover(u32 s, bool top)
{
    for (int k = top ? 1 : 6; k <= (top ? 4 : 7); k++)
        for (u32 o : {find_object(s, menuitem_hash(k), 1), value_object(s, k)})
            if (o && LB(o + 41)) {
                g_grid_covered.push_back(o);
                pc_call(fn::SetVisibility, o, 0);
            }
}

// a name is picked on the game's letter grid with a gamepad, and with a finger (a phone has no keys: its letters are tapped,
// grid_tap); the keyboard types it
static bool name_by_grid() { return window_input_kind() == 1 || window_finger(); }

static const char *const kGridBlurb = "Pick the letters. The last key of the grid makes it.";
static const char *const kTypeBlurb = "Type the name. Enter makes it, Esc leaves it.";
static std::string g_type_line, g_grid_line;    // those of the name being typed

bool pc_name_grid(std::function<void(const std::string &name)> done, bool grid, const char *type_line, const char *grid_line, const std::string &start)
{
    PcPage *pg = g_current_page;
    u32 s = grid_screen();
    if (g_grid_kb || !s || !page_live() || pg->cur < 1) return false;
    u32 row = find_object(s, menuitem_hash((int)pg->cur), 1), anchor = find_object(s, GRID_ANCHOR, 2);
    if (!row || !anchor || !find_object(s, name_place_hash(0), 1)) return false;
    // the name is typed in the row that asked, where the Player Names screen has its values
    const float y = row_home(row) + 2.0f;
    // and across, after the row's own words: the port's place, 285, was made for "New Profile", and the Russian disc's, a
    // third longer, ran under the name's first letter (the user's picture, 2026-12-03). The places 15 apart, closer where 15 of them
    // would run past 600 (the panel's rows end at 630).
    const int label_w = (int)pc_call(fn::ObjectWidth, row);
    const float from = std::max(kNameX, fl(row + 48) + (float)(label_w > 0 && label_w < 640 ? label_w : 0) + 12.0f);
    const float step = std::clamp((600.0f - from) / (float)kNamePlaces, 10.0f, kNameStep);
    for (int i = 0; i < kNamePlaces; i++)
        if (u32 o = find_object(s, name_place_hash(i), 1)) {
            pc_call_f(fn::SetY, o, y);
            set_fl(o + 48, from + step * (float)i);
            SB(o + 43, 4);
        }
    g_name_from = from;                             // name_show lays the letters out from here by their own widths
    const bool top = pg->cur >= 5;
    if (grid) grid_cover(s, top);
    const u32 kb = galloc(0x100);
    if (!kb) return false;
    pc_call(0x24c458, kb, page_hash(*pg));          // tKeyboard::tKeyboard(screen hash)
    if (top) set_fl(kb + 0xc4, 66.0f);              // where its heading stands: the copy's own place is the Player Names screen's, 272
    // tKeyboard::Activate(player 1) takes player 1's name for its own edit text (+0x84, 8 bytes); here it stays empty. (It was the
    // name in Fred that was emptied, for as long as the grid was up: the game closed then saved the profile without it.)
    pc_call(0x24c708, kb, 0);
    memset(host(kb + 0x84), 0, 8);
    pc_call(0x24cd40, kb);                          // tKeyboard::SyncEditWithDisplay
    pc_call(0x16d448, 0x31a6e8);                    // SetHelpOverride: the letters' Help, as NameEntry has it while its grid is up
    g_grid_typed = !grid;
    if (!grid) {
        pc_call(0x1454e8, page_hash(*pg), GRID_GROUP, 0);       // the group's visibility
        window_text_begin();
    }
    g_edit = NameEdit();
    for (const char ch : start) g_edit.key((unsigned char)ch);
    name_show(s, true);
    g_grid_kb = kb;
    g_grid_self = g_current_self;
    g_grid_done = std::move(done);
    g_type_line = type_line ? type_line : kTypeBlurb;
    g_grid_line = grid_line ? grid_line : kGridBlurb;
    pc_set_blurb(grid ? g_grid_line : g_type_line);
    return true;
}

bool pc_name_grid_up() { return g_grid_kb != 0; }
int pc_name_grid_mode() { return !g_grid_kb ? 0 : g_grid_typed ? 1 : 2; }

static void grid_to_typed();

// the page's event while the name is typed; false: the page's own tick goes on
static bool grid_event(u32 msg, u32 data)
{
    const u32 kb = g_grid_kb;
    if (msg == 18) {
        pc_call(0x24d088, kb, msg, data);           // tKeyboard::HandleEvent: its Tick
        return false;
    }
    if (msg > 17) return true;
    static const bool grid_log = getenv("HP2_GRIDLOG") != nullptr;      // which message each button is
    if (grid_log && msg != 4) fprintf(stderr, "grid: message %u\n", msg);
    if (g_grid_typed) {                             // the keyboard is the name's (grid_typed_frame)
        if (msg <= 10) SW(data + 8, 1);
        return true;
    }
    if (!name_by_grid()) {                          // a key: it brings the keyboard back, and is not the grid's
        grid_to_typed();
        if (msg <= 10) SW(data + 8, 1);
        return true;
    }
    u32 s = grid_screen();
    if (msg == 1 || msg == 15 || msg == 16 || msg == 17) {      // Select, the place left and right, Start: the port's name
        const int key = msg == 1 ? (int)(pc_call(0x24cbe0, kb, LW(kb + 0x10), LW(kb + 0x14)) & 0xff) : 0;
        // The grid's last key takes the name. Back (message 17 here: tKeyboard takes the name by it, having no way to leave) leaves
        // it, as Esc does for the keyboard: a profile is made by a key that says so.
        if (msg == 17 || key == ')') {
            SW(data + 8, 0);                        // as tKeyboard answers message 17
            SW(data + 12, 0x1d);                    // the sounds tKeyboard gives each
            grid_end(msg != 17, true);
            return true;
        }
        if (msg == 15 || msg == 16) g_edit.key(msg == 15 ? 1 : 2), SW(data + 12, msg == 15 ? 1 : 2);
        else if (key == '(') g_edit.key(8), SW(data + 12, 0x1a);
        else if (key) g_edit.key(key), SW(data + 12, 0x19);
        if (s) name_show(s, true);
        return true;
    }
    SW(data + 4, 0);                                // any gamepad moves it: the grid hears its player only
    pc_call(0x24d088, kb, msg, data);
    return true;
}

// the keyboard was used while the grid was up: the grid goes, the keys type
static void grid_to_typed()
{
    PcPage *pg = g_current_page;
    u32 s = grid_screen();
    if (pg) pc_call(0x1454e8, page_hash(*pg), GRID_GROUP, 0);
    for (u32 o : g_grid_covered) pc_call(fn::SetVisibility, o, 1);
    g_grid_covered.clear();
    g_grid_typed = true;
    window_text_begin(true);
    if (s) name_show(s, true);
    pc_set_blurb(g_type_line);
}

// each frame: what the keyboard typed into the page's name; Enter takes it, Esc leaves it. The way of typing is the device's that was
// used last: a gamepad's button brings the grid, a key takes it away.
static void grid_typed_frame()
{
    name_typing_watch();
    window_text_arm(g_grid_kb != 0 || g_name_armed);
    if (g_grid_kb && !g_grid_typed && !name_by_grid()) grid_to_typed();
    if (!g_grid_kb || !g_grid_typed) return;
    if (name_by_grid()) {
        PcPage *pg = g_current_page;
        u32 s = grid_screen();
        window_text_end();                          // and the button that said so is not the grid's first
        g_grid_typed = false;
        if (s && pg) {
            pc_call(0x1454e8, page_hash(*pg), GRID_GROUP, 1);
            grid_cover(s, pg->cur >= 5);
        }
        g_edit.cur = (int)g_edit.text.size();       // the grid types at the end
        if (s) name_show(s, true);
        pc_set_blurb(g_grid_line);
        return;
    }
    bool typed = false;
    while (const int ch = window_text_next()) {
        if (ch == 13 || ch == 27) {
            grid_end(ch == 13, true);
            return;
        }
        g_edit.key(ch);
        typed = true;
    }
    if (typed)
        if (u32 s = grid_screen()) name_show(s, true);
}

// The same for a name tKeyboard itself holds (the Player Names screen's, 7 characters): the port's text and cursor into its edit text
// (+0x84) and place (+0x7c), shown by its SyncEditWithDisplay (0x24cd40).
static void kb_typed_begin(u32 kb)
{
    pc_call(0x1454e8, LW(kb), GRID_GROUP, 0);
    g_edit = NameEdit();
    g_edit.max = 7;
}

static void kb_typed_show(u32 kb)
{
    memset(host(kb + 0x84), 0, 8);
    memcpy(host(kb + 0x84), g_edit.text.data(), g_edit.text.size());
    SW(kb + 0x7c, (u32)(g_edit.cur < 7 ? g_edit.cur : 6));
    pc_call(0x24cd40, kb);
}

static bool page_event(PcPage &pg, u32 self, u32 msg, u32 data)
{
    if (g_grid_kb && self == g_grid_self) return grid_event(msg, data);
    if (g_row_edit && (msg == 1 || (msg >= 6 && msg <= 9) || msg == 17)) {
        if (msg == 8 || msg == 9) SW(data + 8, 1);          // the highlight stays on the row
        if (msg == 17) SW(data + 8, 0);                     // Back is the editing's: the screen stays
        if (msg == 6 || msg == 7) SW(data + 12, msg == 6 ? 1 : 2);      // the sound of Left and Right
        const std::function<bool(int)> fn = g_row_edit;
        if (!fn((int)msg)) g_row_edit = nullptr;
        page_refresh(pg);
        return true;
    }
    const int slot = menuitem_slot(LW(data)), total = (int)pg.rows.size(), slots = shape_of(pg).count;
    bool known = slot >= 1 && slot <= total && slot <= slots;
    const int row = pg.top + slot;
    switch (msg) {
    case 4:                                 // MENUITEM_HIGHLIGHT: the help line and the arrows
        if (!known) return true;
        pg.cur = (u32)slot;
        if (!g_riding) {                    // (the highlight riding with its row under a finger: the same row, its line stays)
            blurb_text(self + 100, row_blurb(pg.rows[(size_t)row - 1]));
            pc_call(fn::BlurbAnimate, self + 100);
        }
        page_refresh(pg);
        return true;
    case 8: case 9: {                       // up and down: past the seventh slot the rows move under it. Param 1 keeps the selection where it is
        if (!known) return true;
        const bool down = msg == 9;
        // The next row that can be chosen, past any greyed ones. HDR, greyed on a usual screen, came to the seventh slot with the row of
        // Track Animations: the highlight cannot stand there, the list moved only from there, and the game goes round to the first slot
        // when it finds none after the sixth, so that nothing below HDR was ever reached (the user, 2026-12-23).
        int to = row;
        do to += down ? 1 : -1;
        while (to >= 1 && to <= total && pg.rows[(size_t)to - 1].disabled && pg.rows[(size_t)to - 1].disabled());
        if (to < 1 || to > total) {
            SW(data + 8, 1);                // none: the highlight stays, no round, on a short page either (the user, 2026-11-28: "on the short
                                            //  ones the frame flies round to the top")
        } else if (to <= pg.top || to > pg.top + slots) {
            const int was = pg.top;
            pg.top = down ? to - slots : to - 1;                  // the list moves till that row is in the last or the first slot
            if (pg.top + slot == to) {
                SW(data + 8, 1);
                blurb_text(self + 100, row_blurb(pg.rows[(size_t)to - 1]));
                pc_call(fn::BlurbAnimate, self + 100);
            }
            page_refresh(pg);
            page_gray(pg, false);           // when the highlight did not stay: every slot up to the row's is greyed now, and the game goes on to it
            slide_start(down, std::abs(pg.top - was));
        }                                   // else it is in sight: the game goes to it, past the greyed ones itself
        return true;
    }
    case 1: case 6: case 7: {               // Select, Left, Right
        if (!known) return true;
        PcRow &r = pg.rows[(size_t)row - 1];
        int dir = msg == 6 ? -1 : msg == 7 ? 1 : (r.value && !r.select_opens ? 1 : 0);
        if (msg != 1 && (!r.value || row_select_only(r))) return true;
        if (r.disabled && r.disabled()) return true;
        if (r.change) r.change(dir);
        if (pc_asking()) return true;       // the row asks first: nothing has changed yet
        if (msg != 1) SW(data + 12, msg == 6 ? 1 : 2);      // the sound of Left and Right
        if (pg.on_change) pg.on_change(pg);                 // (here, not in the row's own change: that is one of the rows made anew)
        page_refresh(pg);
        if (g_current_page == &pg) page_gray(pg, false);
        return true;
    }
    case 21:                                // a question's answer (pc_ask)
        ask_answer(data);
        return true;
    case 17:                                // Back (FlailerScreenList::MoveToPreviousScreen: Param 0, and the screen stays)
        if (pg.on_back) {
            SW(data + 8, 0);                // as tKeyboard answers it
            pg.on_back();
        }
        return true;
    case 18:                                // SCREEN_TICK: the game's own animation
        return false;
    }
    return true;
}

// ---- Extras: DEBUG.not.pretty ---------------------------------------------------------------
// The pause menu has an eighth item the developers left in, Debug (MENUITEM_8, 0x52e039fa): PauseMenu::Activate (0x170738) shows it
// when a function that the released game has returning 0 (0x16fdb0) says so, and hides it otherwise. Its screen, "Debug Menu"
// (PauseDebugMenu, src/PauseMenu.cpp), is the developers' own: the finishing place, car-to-car collisions, the screen's prints, the
// weather, the mirror, the environment mapping, the players' debug info, the easy AI. With the switch on (Options > Extras) the
// item is shown as the game would show it (GrayMenuItem, 0x16d198: 1 is shown and live). Nothing of it is made prettier.
void HOOK_Activate__9PauseMenuUi(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 screen = c.r[5].w[0];
    orig(c);
    if (g_cfg.debug_menu && !lan_race()) pc_call(0x16d198, 0x52e039fa, 1, screen);
#ifdef HP2_DEBUGCAM
    void photo_row_state(u32 screen);
    photo_row_state(screen);
#endif
    lan_pause_menu(screen);                         // (a race on the LAN has not all of its rows)
}

#ifdef HP2_DEBUGCAM
// ---- Photo Mode's row in the pause menu: a trial build's (photomode.cpp has the mode, and the row's text) --------------------
// The user, 2026-12-02: "in the pause, under View Replay". The pause menu ("Pause Menu", 0x605d2bf1) has its rows 31 apart,
// MENUITEM_1..7 at 150..336 (Resume, Restart, Options, View Replay, View Objective, View Cop Controls, Quit), Debug (8) at 387 under
// the panel's bottom line (373); a hidden row keeps its place (GrayMenuItem mode 2 only hides it: its text's +41), so the game's
// panel has seven slots and one of them stands empty in most races (View Objective and View Cop Controls are not both shown).
// FlailerMenu takes every MENUITEM_0..15 the screen has, so the new row is MENUITEM_9, a copy of View Replay's text.
// The first build (16:27) put it a row under View Replay and moved the rest and the panel a row down: the empty slot stayed and the
// panel grew (the user, 2026-12-02: "you made the window a row longer: give it back its own size and put Photo Mode in the free
// row"; and asked, "only then +1 row": the panel grows only when every row is shown). So the rows are laid out as the pause comes up
// (PauseMenu::Activate, which shows and hides them): the shown ones in order, Resume, Restart, Options, View Replay, Photo Mode,
// View Objective, View Cop Controls, one to a slot from the top, and Quit in the last slot as the game has it (the free slot over it); the panel's back (140, 16 x 14.81 high) and its bottom line
// (373) a slot further down only when the shown ones are eight, and Debug under the line with it. The zebra's dark bars stand under
// slots 1, 3, 5 and 7 and stay. The menu goes by its rows' numbers, so Up and Down (and the wheel, and a click's walk) on this screen
// are answered here (photo_menu_step) in the order shown; the row's Select reaches PauseMenu::MenuCallback (0x170c88), which takes
// rows 1..8 only, so it is taken here too.
const char *pc_photo_row_text();            // photomode.cpp
bool pc_photo_allowed();                    // photomode.cpp: not with two players
void pc_photo_request();                    // photomode.cpp: Photo Mode, from the next frame
static const int kPauseOrder[9] = {1, 2, 3, 4, 9, 5, 6, 7, 8};
static u32 menu_now();
static u32 find_menu_screen(u32 hash);
static const u32 kPausePanel = 0xe2a5c626, kPauseLine = 0xe5f201a7, kPauseFade = 0xfac6d50e;
static float g_pause_top, g_pause_line, g_pause_back, g_pause_debug;     // the layout's own: row 1, the line, the back's height, Debug

// The objects made here for the race's project (the row, the hints), each with its project: given back to the heap as that project
// goes (HOOK_UnloaderFlailerChunk). Left behind they were a leak of the game's heap at every race, and the game checks for one as it
// leaves the race (0x168ea0: the free memory of pool 0, 0x257988, against what it was, gp-21444) and, finding it, shows a green
// screen and waits a whole second in a loop on the clock (0x1083f0, 1.0): the user, 2026-12-02, "leaving the race takes 1-2
// seconds longer now" (speed.log: a frame of 1.14 s, the stall watcher in that wait). The playable build frees its own the same
// way (free_pages, with the menus' project).
static std::vector<std::pair<u32, u32>> g_photo_clones;
static void photo_clones_free()
{
    const u32 list = gp() - 22424;
    for (size_t i = 0; i < g_photo_clones.size();) {
        bool alive = false;
        for (u32 p = LW(list); p && p != list && !alive; p = LW(p)) alive = p == g_photo_clones[i].first;
        if (alive) {
            i++;
            continue;
        }
        pc_call(fn::bFree, g_photo_clones[i].second);
        g_photo_clones.erase(g_photo_clones.begin() + (long)i);
    }
}

static void photo_row_add(u32 project)
{
    const u32 s = find_screen(project, PAUSE_SCREEN);
    if (!s || find_object(s, menuitem_hash(9), 1)) return;
    const u32 replay = find_object(s, menuitem_hash(4), 1), first = find_object(s, menuitem_hash(1), 1);
    const u32 debug = find_object(s, menuitem_hash(8), 1);
    if (!replay || !first) return;
    g_pause_top = fl(first + 52);
    g_pause_debug = debug ? fl(debug + 52) : 0.0f;
    g_pause_line = g_pause_back = 0.0f;
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
        if ((s8)LB(o + 40) != 2) continue;
        if (LW(o + 80) == kPauseLine && fl(o + 52) > fl(replay + 52)) g_pause_line = fl(o + 52);
        if (LW(o + 80) == kPausePanel && LW(o + 8) != kPauseFade && fl(o + 60) > 10.0f) g_pause_back = fl(o + 60);
    }
    const u32 mine = clone_object(s, replay, 24);
    g_photo_clones.push_back({project, mine});
    SW(mine + 8, menuitem_hash(9));
    SW(mine + 96, 0);                       // no LanguageID: its own string
    pc_call(fn::SetString, mine, gstr(tr(pc_photo_row_text())));      // (and again as the pause comes up: photo_row_state)
    // the highlight's flare (0xab671c9a, roomy_highlight_texts: the menus' project only) with room for the row's own word, which
    // it copies whole (HOOK_CopyFlailerText): the race's own is the game's size; freed with the project as the row is
    if (const u32 flare = find_object(s, 0xab671c9a, 1); flare && LW(flare + 84) < 40) {
        g_photo_clones.push_back({project, clone_object(s, flare, 40)});
        SW(flare + 8, 0);
    }
    fprintf(stderr, "photo: the pause menu has its Photo Mode row (row 1 at %.0f, the line at %.0f, the back %.2f high)\n", g_pause_top,
            g_pause_line, g_pause_back);
}

static void photo_row_layout()
{
    const u32 s = find_menu_screen(PAUSE_SCREEN);
    if (!s || !find_object(s, menuitem_hash(9), 1) || g_pause_top <= 0.0f) return;
    const float step = 31.0f;
    int slot = 0;
    for (int i = 0; i < 7; i++) {           // Resume .. View Cop Controls, Photo Mode after View Replay (Debug stays under the line)
        const u32 o = find_object(s, menuitem_hash(kPauseOrder[i]), 1);
        if (!o) continue;
        const bool shown = (s8)LB(o + 41) == 1;
        set_fl(o + 52, g_pause_top + step * (float)(shown ? slot : slot > 0 ? slot - 1 : 0));    // (a hidden one under the last shown)
        SB(o + 43, 5);
        if (shown) slot++;
    }
    // Quit keeps the game's place, the panel's last slot (the user, 2026-12-02: "put Quit back in its place at the end of the
    // list"), with the free slot, if any, between it and the rows above; a slot lower when the seven above fill the panel
    if (const u32 quit = find_object(s, menuitem_hash(7), 1)) {
        const int at = slot > 6 ? slot : 6;
        set_fl(quit + 52, g_pause_top + step * (float)at);
        SB(quit + 43, 5);
        if ((s8)LB(quit + 41) == 1) slot = at + 1;
    }
    const float more = slot > 7 ? step * (float)(slot - 7) : 0.0f;
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
        if ((s8)LB(o + 40) != 2) continue;
        if (LW(o + 80) == kPauseLine && g_pause_line > 0.0f && fl(o + 52) > g_pause_line - step)
            set_fl(o + 52, g_pause_line + more), SB(o + 43, 5);
        else if (LW(o + 80) == kPausePanel && LW(o + 8) != kPauseFade && fl(o + 60) > 10.0f && g_pause_back > 0.0f)
            set_fl(o + 60, g_pause_back + more / 16.0f), SB(o + 43, 5);
    }
    if (const u32 debug = find_object(s, menuitem_hash(8), 1); debug && g_pause_debug > 0.0f)
        set_fl(debug + 52, g_pause_debug + more), SB(debug + 43, 5);
    static int told = -1;
    if (told != slot) told = slot, fprintf(stderr, "photo: the pause menu shows %d rows%s\n", slot, more > 0.0f ? ", the panel a row longer" : "");
}

// on PauseMenu::Activate: live, or grey where Photo Mode cannot be (inactive is fully inert: greyed, the menu steps over it, the
// pointer does not pick it, and the select below refuses it as well); then the rows laid out as they are shown
// In a two-player race it is not there at all (the user, 2026-12-02: "in split screen take the inactive Photo Mode away, as is done
// with the cop's rows"): GrayMenuItem's mode 2, which greys the item (0x169cb0) and hides its text (0x144968), as the game does for
// View Cop Controls; the layout then closes up over it. With Cockpit View it is live since 2026-12-04 (photomode.cpp, in_car_pov).
int g_mode_before_menu[2] = {-1, -1};       // (HOOK_SetInputMode)
int pc_player_mode_before_menu(int port) { return g_mode_before_menu[port & 1]; }

void photo_row_state(u32 screen)
{
    pc_call(fn::GrayMenuItem, menuitem_hash(9), pc_two_player_race() ? 2 : pc_photo_allowed() ? 1 : 0, screen);
    // the row's word in the language in use, which the pause's Options may have changed since the race's project came
    if (const u32 s = find_menu_screen(PAUSE_SCREEN))
        if (const u32 row = find_object(s, menuitem_hash(9), 1)) pc_call(fn::SetString, row, gstr(tr(pc_photo_row_text())));
    photo_row_layout();
}

// ---- Photo Mode's picture: its hints, the HUD's screens, the music ---------------------------------------------------------
// The hints are the main menu's kind (the user, 2026-12-02: "take the hints' bar away and make them in the style of the main
// menu's widgets", "as Help / Back"; the line on a dark band before): each a button's icon and a word, grey, in the hints' font
// (a9bfda04) at its own size, at the foot of the picture with nothing under them. Under the pointer the word goes orange as Back's
// does (its icon keeps the grey), and a click on it is that button (photomode.cpp). Copies of NEXT (0x0019de3e, the race's
// project), raised as Previous's and Next's icons are (native.cpp): two to a hint, the icon (the game's help character, 0x80 on:
// pc_paint_buttons draws it as the device in use has the menus' button) and the words. They stand on the replays' letterbox
// screen (0xddce04a3), which only ReplayScreen shows: its own bars, lines and logo are hidden while the hints are up and given
// back as they go. On a wide picture all of it stays in the 4:3 block (pc_hud_up is false in Photo Mode), where the pointer's
// numbers are.
// The first build (17:00) had one text to a hint ("icon word") in centred rows, spaced by the game's GetWidth: that counts the
// icon's character by the words' font, narrower than the key's cap drawn, and each hint ran into the next (the user's picture,
// 2026-12-02: "lay the widgets out more UI-friendly ... the buttons aligned and the text neat"). Now a grid, three columns by
// three rows (photomode.cpp says which hint is where): the icons of a column on one line, the words a cap's width after them, a
// column as wide as the widest text its hints can have (an effect's longest name: nothing moves as they change), the grid centred
// across the 640, its last row at the foot (Next's line, 430), the others 29 apart (Previous's). A slot with no hint now (Rotate
// on a track's camera) is left empty: the others keep their places.
static const u32 kLetterbox = 0xddce04a3, kHintSource = 0x0019de3e;
static const int kPhotoHintsMost = 10, kPhotoObjects = 2 * kPhotoHintsMost;   // object 2i the icon, 2i + 1 the words
static const u32 kHintGrey = 0x80808080u, kHintLit = 0x80004080u;
static const float kHintCap = 34.0f, kHintColumnGap = 28.0f, kHintRowStep = 29.0f, kHintFoot = 430.0f;
const char *pc_photo_hint_name();            // photomode.cpp (the objects' names, no text of the menus)
static u32 g_photo_hint_hashes[kPhotoObjects];
static u32 photo_hint_hash(int i)
{
    u32 &h = g_photo_hint_hashes[i];
    if (!h) h = pc_hash((std::string(pc_photo_hint_name()) + "_" + std::to_string(i)).c_str());
    return h;
}
bool pc_photo_hint_object(u32 o)             // native.cpp: its icon raised as Previous's and Next's are (the names as made, no call)
{
    if (!pc_photo_on()) return false;
    for (int i = 0; i < kPhotoObjects; i++)
        if (g_photo_hint_hashes[i] && LW(o + 8) == g_photo_hint_hashes[i]) return true;
    return false;
}

static void photo_hint_add(u32 project)
{
    const u32 s = find_screen(project, kLetterbox);
    if (!s || find_object(s, photo_hint_hash(0), 1)) return;
    u32 src = 0;
    for (u32 sc = LW(project + 12); !src && sc && sc != project + 12; sc = LW(sc)) src = find_object(sc, kHintSource, 1);
    if (!src) return;
    for (int i = 0; i < kPhotoObjects; i++) {
        const u32 t = clone_object(s, src, 40);
        g_photo_clones.push_back({project, t});
        SW(t + 8, photo_hint_hash(i));
        SW(t + 96, 0);                      // no LanguageID: its own string
        SW(t + 92, kHintGrey);
        set_fl(t + 48, 24.0f);
        set_fl(t + 52, kHintFoot);
        set_fl(t + 56, 1.0f), set_fl(t + 60, 1.0f);
        SB(t + 41, 0);
    }
    fprintf(stderr, "photo: the letterbox screen has %d hints\n", kPhotoHintsMost);
}

static u32 letterbox_screen()
{
    const u32 list = gp() - 22424;
    for (u32 p = LW(list); p && p != list; p = LW(p))
        if (const u32 s = find_screen(p, kLetterbox); s && find_object(s, photo_hint_hash(0), 1)) return s;     // (the one with the hints)
    return 0;
}

struct PhotoKept { u32 o; u8 vis; };
static std::vector<PhotoKept> g_photo_kept;
static u32 g_photo_lb;
static std::string g_photo_key;              // what is laid out now (the same again: nothing to do)
static int g_photo_count;
static float g_photo_box[kPhotoHintsMost][4]; // each hint's place in the 640 x 480: x, y, width (cap and words), shown
static int g_photo_lit = -1;

// a text's width in the 640's pixels, by the game's own measure (FlailerObjectChunk::GetWidth, 0x140588: the string's characters'
// advances in the object's font, times its x scale), measured on the words' object itself; kept, as the font does not change
static float hint_width(u32 o, const std::string &text)
{
    static std::map<std::string, float> known;
    if (const auto k = known.find(text); k != known.end()) return k->second;
    pc_call(fn::SetString, o, gstr(text));
    const int w = (int)pc_call(0x140588, o);
    if (w <= 0 || w >= 640) return 11.0f * (float)text.size();     // (no font yet: a guess, not kept)
    return known[text] = (float)w;
}

void pc_photo_hints(const std::vector<PhotoHint> &hints)
{
    if (hints.empty()) {
        if (!g_photo_lb) return;
        for (const PhotoKept &k : g_photo_kept) pc_call(fn::SetVisibility, k.o, k.vis), SB(k.o + 43, 5);
        g_photo_kept.clear();
        for (int i = 0; i < kPhotoObjects; i++)
            if (const u32 t = find_object(g_photo_lb, photo_hint_hash(i), 1)) pc_call(fn::SetVisibility, t, 0);
        pc_call(0x16eb68, kLetterbox, 1);   // FlailerSetScreenVisibility(, hidden)
        g_photo_lb = 0;
        g_photo_key.clear();
        g_photo_count = 0;
        g_photo_lit = -1;
        return;
    }
    if (!g_photo_lb) {
        const u32 s = letterbox_screen();
        if (!s || !find_object(s, photo_hint_hash(0), 1)) return;
        g_photo_lb = s;
        for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
            if ((s8)LB(o + 40) != 2) continue;
            g_photo_kept.push_back({o, LB(o + 41)});
            pc_call(fn::SetVisibility, o, 0);  // the replay's bars, their lines, the logo
            SB(o + 43, 5);
        }
        pc_call(0x16eb68, kLetterbox, 0);
    }
    std::string key;
    for (const PhotoHint &h : hints) key += std::to_string(h.col) + std::to_string(h.row) + h.icon + h.label + '\n';
    if (key == g_photo_key) return;
    u32 obj[kPhotoObjects] = {};
    for (int i = 0; i < kPhotoObjects; i++)
        if (!(obj[i] = find_object(g_photo_lb, photo_hint_hash(i), 1))) return;
    g_photo_key = key;                      // (once they are there: a failed look is tried again)
    const int n = std::min((int)hints.size(), kPhotoHintsMost);
    // the columns: each as wide as the widest text its hints can have, after the cap
    float col_w[3] = {};
    int rows = 1;
    for (int i = 0; i < n; i++) {
        const PhotoHint &h = hints[(size_t)i];
        const int c = std::clamp(h.col, 0, 2);
        float w = hint_width(obj[2 * i + 1], h.label);
        for (const std::string &a : h.alts) w = std::max(w, hint_width(obj[2 * i + 1], a));
        col_w[c] = std::max(col_w[c], kHintCap + w);
        rows = std::max(rows, std::clamp(h.row, 0, 2) + 1);
    }
    // The columns' gaps narrower where the three would not fit in the 640 with 8 to spare at each side, down to 8: the 2D is cut at
    // the 4:3 block's edges, and the Russian disc's longer words had the first column's keys cut off (the user's picture, 2026-12-03)
    float words = 0.0f, col_x[3] = {};
    int cols = 0;
    for (int c = 0; c < 3; c++)
        if (col_w[c] > 0.0f) words += col_w[c], cols++;
    const float gap = cols > 1 ? std::clamp((624.0f - words) / (float)(cols - 1), 8.0f, kHintColumnGap) : 0.0f;
    const float across = words + gap * (float)(cols > 1 ? cols - 1 : 0);
    float x = std::max(8.0f, 320.0f - across * 0.5f);
    for (int c = 0; c < 3; c++)
        if (col_w[c] > 0.0f) col_x[c] = x, x += col_w[c] + gap;
    for (int i = 0; i < kPhotoHintsMost; i++) {
        g_photo_box[i][3] = 0.0f;
        if (i >= n) {
            pc_call(fn::SetVisibility, obj[2 * i], 0), pc_call(fn::SetVisibility, obj[2 * i + 1], 0);
            continue;
        }
        const PhotoHint &h = hints[(size_t)i];
        const int c = std::clamp(h.col, 0, 2), r = std::clamp(h.row, 0, 2);
        const float hx = col_x[c], hy = kHintFoot - kHintRowStep * (float)(rows - 1 - r);
        const char icon[2] = {h.icon, 0};
        pc_call(fn::SetString, obj[2 * i], gstr(icon));
        pc_call(fn::SetString, obj[2 * i + 1], gstr(h.label));
        for (int k = 0; k < 2; k++) {
            const u32 o = obj[2 * i + k];
            SW(o + 92, kHintGrey);
            set_fl(o + 48, hx + (k ? kHintCap : 0.0f)), set_fl(o + 52, hy);
            pc_call(fn::SetVisibility, o, 1);
            SB(o + 43, 5);
        }
        g_photo_box[i][0] = hx, g_photo_box[i][1] = hy, g_photo_box[i][2] = kHintCap + hint_width(obj[2 * i + 1], h.label);
        g_photo_box[i][3] = 1.0f;
    }
    g_photo_count = n;
    g_photo_lit = -1;
}

// The hint under the pointer (x, y: the 4:3 block's 512 x 448, as window_mouse gives them), -1 for none; its words lit as Back's
int pc_photo_hint_at(float x, float y, bool inside)
{
    int over = -1;
    if (g_photo_lb && inside) {
        const float px = x / 0.8f, py = y * (480.0f / 448.0f);       // in the 640 x 480 the hints are laid out in
        for (int i = 0; i < g_photo_count; i++) {
            const float *b = g_photo_box[i];
            if (b[3] > 0.0f && px >= b[0] - 4.0f && px < b[0] + b[2] + 8.0f && py >= b[1] && py < b[1] + kHintRowStep) over = i;
        }
    }
    if (over != g_photo_lit && g_photo_lb)
        for (int i = 0; i < kPhotoHintsMost; i++)
            if (const u32 o = find_object(g_photo_lb, photo_hint_hash(2 * i + 1), 1)) {
                const u32 color = i == over ? kHintLit : kHintGrey;
                if (LW(o + 92) != color) SW(o + 92, color), SB(o + 43, 7);
            }
    g_photo_lit = over;
    return over;
}

// The HUD: every screen up as Photo Mode starts is hidden and shown again as it ends; a screen that comes up meanwhile (the
// jukebox's song window as a song starts) is hidden as well and stays so. The hints' screen is the one left.
static std::vector<u32> g_photo_screens;
static std::vector<u32> visible_screens()
{
    std::vector<u32> v;
    for (u32 i = 0; i < 8; i++)
        if (const u32 chunk = LW(0x2f0a20 + 232 + 4 * i)) v.push_back(LW(chunk + 8));
    return v;
}
void pc_photo_screens(int what)            // 1 hide (Photo Mode starts), 0 show again (it ends), 2 hide what came up since
{
    if (what == 0) {
        for (u32 h : g_photo_screens) pc_call(0x16eb68, h, 0);
        g_photo_screens.clear();
        return;
    }
    for (u32 h : visible_screens()) {
        if (h == kLetterbox) continue;
        if (what == 1 && h != PAUSE_SCREEN) g_photo_screens.push_back(h);
        pc_call(0x16eb68, h, 1);
    }
}

static u32 menu_row_item(u32 menu, int row)
{
    for (u32 item = LW(menu); item && item != menu; item = LW(item))
        if (LW(item + 12) == menuitem_hash(row)) return item;
    return 0;
}
static bool menu_row_usable(u32 menu, int row)
{
    const u32 item = menu_row_item(menu, row);
    return item && (LW(item + 8) & 1) != 0;
}

static int menu_row_now(u32 menu)
{
    const u32 cur = LW(menu + 8);
    return cur ? (int)(LW(cur + 12) - menuitem_hash(1)) + 1 : 0;
}

// The pause menu with Photo Mode's row: its menu, 0 for any other
static u32 photo_pause_menu(u32 menu)
{
    return menu && LW(menu + 20) == PAUSE_SCREEN && menu_row_item(menu, 9) ? menu : 0;
}

// a step up or down, in the order shown, to the next row that can be chosen (as the game steps, round over the ends)
static void photo_menu_step(u32 menu, bool down)
{
    const int row = menu_row_now(menu);
    int at = -1;
    for (int i = 0; i < 9; i++)
        if (kPauseOrder[i] == row) at = i;
    if (at < 0) at = down ? 8 : 0;
    for (int k = 1; k <= 9; k++) {
        const int next = kPauseOrder[(at + (down ? k : 9 - k)) % 9];
        if (!menu_row_usable(menu, next)) continue;
        if (next != row) {
            pc_call(0x16a3a8, menu, menuitem_hash(next));       // FlailerMenu::SetActiveMenuItem
            pc_call(0x16e038, down ? 4 : 3);                    // MakeFrontendSound: down / up
        }
        break;
    }
}

// FlailerScreenList::JoyHandler's event on the pause menu (a0 port, a1 event, a2 pressed): true when it was taken here
static bool photo_menu_event(Ctx &c)
{
    if (screen_name() != "Pause Menu" || pc_popup_up() || pc_help_up()) return false;
    const u32 menu = photo_pause_menu(menu_now());
    if (!menu) return false;                // (a pause screen loaded before the row was made: the game's own way)
    const u32 event = c.r[5].w[0], pressed = c.r[6].w[0] & 0xff;
    const bool up = event == 3 || event == 20, down = event == 4 || event == 21;
    const int row = menu_row_now(menu);
    // (the list busy, 0x1e4170 on its +452, a screen coming or going: the game drops the event there; so it is left to the game)
    if (const u32 list = c.r[7].w[0]; list && pc_call(0x1e4170, LW(list + 452))) return false;
    // The game's own frame de-dup (FlailerScreenList::JoyHandler's head, which this runs before): one pressed event a frame, per
    // port in two-player screens (gp-21224), else for both; the frame's number at gp-19580, the last taken at gp-21216 [slot].
    // A key of the menus presses the D-pad's direction and pushes the stick (window.cpp), Up and ANA_UP in the same frame: taken
    // both, the keyboard stepped two rows at a time (the user, 2026-12-02: "the keyboard goes through the rows one apart").
    if ((up || down || (event == 9 && row == 9)) && pressed) {
        const u32 slot = gp() - 21216 + 4 * (LW(gp() - 21224) ? c.r[4].w[0] : 0);
        if (LW(slot) == LW(gp() - 19580)) return true;
        SW(slot, LW(gp() - 19580));
    }
    if (up || down) {
        if (pressed) photo_menu_step(menu, down);
        return true;
    }
    if (event == 9 && row == 9) {           // Cross on Photo Mode
        if (pressed && menu_row_usable(menu, 9)) {
            pc_call(0x16e038, 5);
            pc_photo_request();
        }
        return true;
    }
    return false;
}

// the pointer's click on a row (mouse_frame): Photo Mode's is taken here
static bool photo_menu_click(u32 menu)
{
    if (screen_name() != "Pause Menu" || menu_row_now(menu) != 9) return false;
    if (menu_row_usable(menu, 9)) {
        pc_call(0x16e038, 5);
        pc_photo_request();
    }
    return true;
}
#endif

// ---- Options -------------------------------------------------------------------------------
// Nine rows over the screen's seven slots, scrolling as a page does. A row of the game's goes to it as the item that does its job
// (Audio 1, Display 3, Load/Save 4, Names 5, Credits 6; item 7, Languages, is hidden on NTSC); the others open the port's pages.
// The labels and the help line are the port's, by the row.
enum { OPT_GAME, OPT_CONTROLS, OPT_GRAPHICS, OPT_PROFILES, OPT_LANGUAGES, OPT_EXTRAS };
static const struct {
    const char *label, *blurb;
    int kind, item;
} kOptions[] = {
    {"Audio", "Set the volume and the Jukebox.", OPT_GAME, 1},
    {"Controls", "Keyboard and gamepad.", OPT_CONTROLS, 0},
    {"Graphics", "Window, resolution, detail.", OPT_GRAPHICS, 0},
    {"HUD", "Set what you want to see.", OPT_GAME, 3},
    {"Profiles", "Choose, add or delete a profile.", OPT_PROFILES, 4},
    {"Player Names", "Set your player names.", OPT_GAME, 5},
    {"Languages", "Choose the language of the game.", OPT_LANGUAGES, 0},
    {"Extras", "Bonus features of the game.", OPT_EXTRAS, 0},
    {"Credits", "See who made this game.", OPT_GAME, 6},
};
static const int kOptionsRows = (int)(sizeof kOptions / sizeof kOptions[0]);
static int g_opt_top;
static int options_top() { return g_opt_top; }
static std::string g_languages_page = "PC Languages";

static void options_refresh()
{
    u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, OPTIONS_SCREEN) : 0;
    if (!s) return;
    if (g_opt_top > kOptionsRows - 7) g_opt_top = kOptionsRows - 7;
    for (int k = 1; k <= 7; k++)
        if (u32 o = find_object(s, menuitem_hash(k), 1)) set_text(o, kOptions[g_opt_top + k - 1].label);
    if (u32 a = find_object(s, SCROLL_UP_ARROW, 2)) pc_call(fn::SetVisibility, a, g_opt_top > 0 ? 1 : 0);
    if (u32 a = find_object(s, SCROLL_DOWN_ARROW, 2)) pc_call(fn::SetVisibility, a, g_opt_top + 7 < kOptionsRows ? 1 : 0);
}

static int highlighted_slot();
// the Options screen's list a row on by a finger (list_frame); self 0: only whether it can
static bool options_finger_step(bool down, u32 self)
{
    if (down ? g_opt_top + 7 >= kOptionsRows : g_opt_top <= 0) return false;
    if (!self) return true;
    const int was = highlighted_slot(), row = g_opt_top + was - 1;
    g_opt_top += down ? 1 : -1;
    options_refresh();
    if (was >= 1 && was <= 7 && ride_highlight(row - g_opt_top + 1, was)) return true;     // (the highlight with its row)
    const int cur = highlighted_slot();
    if (cur >= 1 && cur <= 7) {
        blurb_text(self + 100, kOptions[g_opt_top + cur - 1].blurb);
        pc_call(fn::BlurbAnimate, self + 100);
    }
    return true;
}

// the slot of the menu on screen that has the highlight, 1..: the game's menu (as mouse_frame finds it), its current item's object hash
static int highlighted_slot()
{
    u32 list = LW(gp() - 21324), node = list ? LW(list + 412) : 0;
    u32 screens = node ? node + 8 : 0, screen = screens ? LW(screens) : 0;
    u32 menu = screen && screen != screens ? LW(screen + 8) : 0;
    u32 item = menu ? LW(menu + 8) : 0;
    const int k = item ? menuitem_slot(LW(item + 12)) : 0;
    return k > 0 ? k : 0;
}

static bool options_event(u32 self, u32 msg, u32 data, Ctx &c, void (*orig)(Ctx &))
{
    const int slot = (int)(LW(data) - menuitem_hash(1)) + 1;
    if (slot < 1 || slot > 7) return false;
    const int row = g_opt_top + slot - 1;   // into kOptions
    switch (msg) {
    case 4:                                 // the highlight: the row's help line
        if (!g_riding) {                    // (riding with its row under a finger: the same row, its line stays)
            blurb_text(self + 100, kOptions[row].blurb);
            pc_call(fn::BlurbAnimate, self + 100);
        }
        return true;                        // as a page: the game's would put the slot's own help line
    case 8: case 9: {                       // up and down: past the seventh slot the rows move under it
        const bool down = msg == 9;
        if (down ? slot == 7 && row + 1 < kOptionsRows : slot == 1 && g_opt_top > 0) {
            g_opt_top += down ? 1 : -1;
            SW(data + 8, 1);                // Param 1: the highlight stays on its slot
            options_refresh();
            slide_start(down);
            blurb_text(self + 100, kOptions[g_opt_top + slot - 1].blurb);
            pc_call(fn::BlurbAnimate, self + 100);
            return true;
        }
        if (down ? slot == 7 : slot == 1) {
            g_opt_top = down ? 0 : kOptionsRows - 7;    // round: the game's menu goes to the other end
            g_list_round++;
            options_refresh();
        }
        return true;
    }
    case 1: {
        const auto &o = kOptions[row];
        if (o.kind == OPT_CONTROLS) pc_open_page(g_controls_page.c_str());
        else if (o.kind == OPT_GRAPHICS) pc_open_page(g_graphics_page.c_str());
        else if (o.kind == OPT_LANGUAGES) pc_open_page(g_languages_page.c_str());
        else if (o.kind == OPT_EXTRAS) pc_open_page("PC Extras");
        else if (o.kind == OPT_PROFILES && !g_profiles_page.empty()) pc_open_page(g_profiles_page.c_str());
        else {
            u32 mine = LW(data);
            SW(data, menuitem_hash(o.item));
            orig(c);
            SW(data, mine);
        }
        return true;
    }
    case 6: case 7:
        return true;
    }
    return false;
}

// the Options screen gets the scroll arrows of Audio's list, as a page with more than seven rows does, and its seven labels room for
// any row's in any language: each is put back as a copy with 32 characters (the game's have the length of their own word)
static void add_options_arrows(u32 project)
{
    u32 s = find_screen(project, OPTIONS_SCREEN), audio = find_screen(project, AUDIO_SCREEN);
    if (!s || !audio || find_object(s, SCROLL_UP_ARROW, 2)) return;
    for (int k = 1; k <= 7; k++) {
        u32 o = find_object(s, menuitem_hash(k), 1);
        if (!o || LW(o + 84) >= 32) continue;
        clone_object(s, o, 32);
        const u32 next = LW(o), prev = LW(o + 4);
        SW(prev, next);
        SW(next + 4, prev);
        SH(s + 28, (u16)(LH(s + 28) - 1));
    }
    for (u32 h : {SCROLL_UP_ARROW, SCROLL_DOWN_ARROW})
        if (u32 a = find_object(audio, h, 2)) {
            u32 c = clone_object(s, a);
            SW(c + 88, LW(c + 88) | 0x80000000u);
        }
}

// a change of language: the port's texts again, and the page on screen
void pc_retranslate()
{
    for (auto &t : g_texts) pc_call(fn::SetString, t.first, gstr(tr_label(t.second)));
    pc_refresh_page();
}

// ---- Audio: Master Volume -------------------------------------------------------------------
// A row above the game's first: the list is the objects of a table (AUDIO_LIST), which move a row
// down as FRONTB loads; the constructor's visible area and list get the new row after it runs.
// Its value is shown as the game's rows show theirs: a bar (AUDIO_BAR1) and a marker on it (AUDIO_BAR1_V), copies of the first row's
// made before the rows move down, so they stand where that row stood. The game's markers are placed by FlailerSlider::Animate
// (0x16de30): the bar's left edge plus the value's share of its width. This one is placed the same way, when the value changes.
static const u32 AUDIO_LIST = 0x2b9c30, MONOSTEREO = 0x2932dfca;
static const int AUDIO_SCROLL = 284;        // tScrollingMenuList in the screen
static const int AUDIO_BLURB = 372;         // its tAnimatedBlurb
static const char MASTER_BLURB[] = "Master volume of the game.";

namespace fn {
const u32 ScrollSetVisibleArea = 0x249f28;  // tScrollingMenuList::SetVisibleArea(list, top item, bottom item)
const u32 ScrollAddObject = 0x249f70;       // tScrollingMenuList::AddObject(list, object)
const u32 ScrollMaskDown = 0x24a388, ScrollMaskUp = 0x24a3c0;      // tScrollingMenuList::MoveMaskDown(list), MoveMaskUp(list)
}

static const u32 AUDIO_BAR1 = 0xa29f7a16, AUDIO_BAR1_V = 0xc866642b;
static u32 master_bar_hash() { return pc_hash("PC_MASTER_BAR"); }
static u32 master_marker_hash() { return pc_hash("PC_MASTER_BAR_V"); }

namespace fn {
const u32 SetTopLeftX = 0x1444a0;           // FlailerSetTopLeftX(screen's hash, object's hash, x)
}

static void add_master_row(u32 project)
{
    u32 s = find_screen(project, AUDIO_SCREEN);
    u32 one = s ? find_object(s, menuitem_hash(1), 1) : 0, two = s ? find_object(s, menuitem_hash(2), 1) : 0;
    u32 eight = s ? find_object(s, menuitem_hash(8), 1) : 0, mode = s ? find_object(s, MONOSTEREO, 1) : 0;
    if (!one || !two || !eight || !mode || find_object(s, menuitem_hash(0), 1)) return;
    float y = fl(one + 52), step = fl(two + 52) - y;
    u32 t = clone_object(s, one, 24);
    SW(t + 8, menuitem_hash(0));
    SW(t + 96, 0);
    set_text(t, "Master Volume");
    for (u32 from : {AUDIO_BAR1, AUDIO_BAR1_V})
        if (u32 src = find_object(s, from, 2)) {
            u32 o = clone_object(s, src);
            SW(o + 8, from == AUDIO_BAR1 ? master_bar_hash() : master_marker_hash());
        }
    for (int i = 0; i < 26; i++) {
        u32 o = find_object(s, LW(AUDIO_LIST + i * 4u));
        if (o) set_fl(o + 52, fl(o + 52) + step), SB(o + 43, 5);
    }
}

static void master_show()
{
    u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, AUDIO_SCREEN) : 0;
    u32 bar = s ? find_object(s, master_bar_hash(), 2) : 0, marker = s ? find_object(s, master_marker_hash(), 2) : 0;
    if (!bar || !marker) return;
    // the marker's own width off the bar's: at 100 it ends where the bar ends
    const int width = (int)pc_call(fn::ObjectWidth, bar) - (int)pc_call(fn::ObjectWidth, marker);
    const int x = (int)(fl(bar + 48) + (float)width * (float)g_cfg.volume / 100.0f);
    pc_call(fn::SetTopLeftX, AUDIO_SCREEN, master_marker_hash(), (u32)x);
}

// The Audio list's mask (the slot's highlight: the list's +20, slot 0..6, MI_1..7_MASK). The game's list puts it once, at the
// first highlight after the screen is made (tScrollingMenuList::Highlight, 0x24a248: MENUITEM_k -> slot k - 1, only while it is
// -1 and only for rows 1..7), and from then on moves it itself with Up and Down (MoveMaskUp / Down, 0x24a3c0 / 0x24a388). The
// rows scroll (the list moves MENUITEM_1..11 and the bars: the table at 0x2b9c30); the masks stand still. With the port's
// master row above row 1 the game's k - 1 is one slot off, and the port's first fix (slot 0 at the screen's making) left the
// mask on the top slot whenever the screen came up on another row (back from the Jukebox). So here, at the first highlight
// only, the slot is measured: the still mask whose height the row highlighted stands at (MI_1_MASK and MI_2_MASK give the first
// slot's height and the step), kept within the 7 (a row below the window: the last, as the list then scrolls just so far).
// Then the game moves it, as on the PS2. It is put BEFORE the game handles the highlight: in that same call the screen asks
// the list for its mask (GetCurrentMenuMask, 0x24a368) and sets the highlight's animation on it. (The user's pictures,
// 2026-11-28: "no mask when the menu opens", "mask and highlight on different rows after coming back", and, from a try that put
// every highlight by a model of 8 rows, "past Audio Mode the mask flies down": the screen has 11 rows and the port's.)
static void audio_mask(u32 self, u32 item)
{
    const u32 list = self + AUDIO_SCROLL;
    if ((s32)LW(list + 20) != -1) return;
    const u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, AUDIO_SCREEN) : 0;
    const u32 row = s ? find_object(s, item, 1) : 0;
    const u32 m1 = s ? find_object(s, pc_hash("MI_1_MASK"), 2) : 0, m2 = s ? find_object(s, pc_hash("MI_2_MASK"), 2) : 0;
    if (!row || !m1 || !m2) return;
    const float step = fl(m2 + 52) - fl(m1 + 52);
    if (step < 1.0f) return;
    int slot = (int)std::lround((fl(row + 52) - fl(m1 + 52)) / step);
    slot = slot < 0 ? 0 : slot > 6 ? 6 : slot;
    SW(list + 20, (u32)slot);
}

static u32 sub_value_hash();
static u32 sub_row_hash(u32 screen);
static void menu_row_move(u32 screen, u32 row, u32 before);
void HOOK___18AudioOptionsScreeni(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    u32 self = c.r[4].w[0];
    orig(c);
    u32 ret = c.r[2].w[0], list = self + AUDIO_SCROLL;
    pc_call(fn::ScrollSetVisibleArea, list, menuitem_hash(0), menuitem_hash(6));
    for (u32 o : {menuitem_hash(0), master_bar_hash(), master_marker_hash(), sub_row_hash(AUDIO_SCREEN), sub_value_hash()}) pc_call(fn::ScrollAddObject, list, o);
    menu_row_move(AUDIO_SCREEN, sub_row_hash(AUDIO_SCREEN), menuitem_hash(9));
    master_show();
    c.r[2].d[0] = sx32(ret);
}

// A game's list (Audio's, Display's: tScrollingMenuList) scrolls on Up or Down when its mask is at the edge of its 7 slots and the
// move goes on: the mask stays where it was and the rows slide (0.5 s). Then no pulse for the slide (pulse_quiet_start); and on the
// highlight that follows, the game's own restart of the pulse put out in the same call. (g_list_step: how many rows the step takes, 2 over a
// greyed one, and the list slides by what the mask did not go.)
static int g_list_step;
static void game_list_event(u32 list, u32 msg, u32 data, Ctx &c, void (*orig)(Ctx &), void (*handle)(Ctx &, void (*)(Ctx &)))
{
    const s32 before = (s32)LW(list + 20);
    g_list_step = 1;
    handle(c, orig);
    if ((msg == 8 || msg == 9) && LW(data + 8) != 1 && before != -1 && std::abs((s32)LW(list + 20) - before) < g_list_step) pulse_quiet_start();
    if (msg == 4) pulse_quiet_apply();
}

static void audio_event(Ctx &c, void (*orig)(Ctx &));
void HOOK_HandleEvent__18AudioOptionsScreeniP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    game_list_event(c.r[4].w[0] + AUDIO_SCROLL, c.r[5].w[0], c.r[6].w[0], c, orig, audio_event);
}

// ---- Audio Mode: 5.1 Surround ----------------------------------------------------------------------------------------------
// The row Audio Mode (Options > Audio, and Audio in the pause) goes round Mono, Stereo and Dolby Pro Logic II; the port has a fourth word
// after them (issue 56; the user, 2026-12-25: "one more sound preset, and all the changes in it", and the same evening "we will rename the
// mode", for it is no Dolby's any more). To the game it is its own Dolby Pro Logic II, mode 2: in that mode it gives every sound an angle all
// round, and by that angle the mixer sends each voice to its speakers (spu2.cpp, speakers.h). Which of the two is meant is in hp2.ini
// (surround), not in the profile's save: the save keeps the game's three modes as the PS2 knows them, and the speakers are this PC's. With any
// of the game's three nothing changes.
static const u32 kAudioMode = 0x3358f0 - 18892;     // gp-18892, what sound::GetAudioMode gives: 0 Mono, 1 Stereo, 2 Dolby Pro Logic II
static const u32 kModeProLogic = 2;
bool pc_surround_wanted() { return g_cfg.surround && LW(kAudioMode) == kModeProLogic; }

namespace fn {
const u32 FlailerSetLanguageID = 0x1449a8;  // FlailerSetLanguageID(screen's hash, object's hash, id)
const u32 GetTranslatedString = 0x21e560;   // GetTranslatedString(id)
const u32 RedrawModeOptions = 0x1efb38, RedrawModePause = 0x171680;     // the screens' RedrawAudioMode(screen, mode)
}

// ---- Subwoofer: the row under Audio Mode, on both screens ------------------------------------------------------------------
// (The user, 2026-12-25: "right under the sound mode a selector Subwoofer on off. With all the other modes it is inactive, only with 5.1. But
// inactive it does not keep one from going through the menu".) The bass speaker's channel (spu2.cpp), On at first. Its word is one of the
// port's on both screens. In the three modes of the game's it is greyed the game's own way (GrayMenuItem): its menu steps over it, the pointer
// does not take it, its word is dim. Audio Mode's word is drawn as a screen is made and at every change of it, and this row's state with it.
static u32 find_menu_screen(u32 hash);
static u32 sub_value_hash()
{
    static const u32 h = pc_hash("PC_SUBWOOFER");
    return h;
}
// Options > Audio has the game's rows 1..11, the pause's 1..6
static u32 sub_row_hash(u32 screen)
{
    static const u32 options = menuitem_hash(12), pause = menuitem_hash(7);
    return screen == AUDIO_SCREEN ? options : pause;
}
static bool sub_row_live() { return pc_surround_wanted(); }

static void sub_row_show(u32 screen)
{
    const u32 s = find_menu_screen(screen), value = s ? find_object(s, sub_value_hash(), 1) : 0;
    if (!value) return;
    const bool live = sub_row_live();
    pc_call(fn::SetString, value, gstr(tr(g_cfg.subwoofer ? "On" : "Off")));
    pc_call(fn::SetAlpha, value, live ? 128 : 40);
    SB(value + 43, 5);
    pc_call(fn::GrayMenuItem, sub_row_hash(screen), live ? 1 : 0, screen);
}

// Left or Right on it; the event's sound at `data` +12, as the game's rows have
static void sub_row_change(u32 screen, u32 msg, u32 data)
{
    g_cfg.subwoofer = !g_cfg.subwoofer;
    pc_config_save();
    sub_row_show(screen);
    SW(data + 12, msg == 6 ? 1 : 2);
}

static void audio_mode_word(Ctx &c, void (*orig)(Ctx &), u32 screen)
{
    g_pc_ctx = &c;
    if (c.r[5].w[0] == kModeProLogic && g_cfg.surround) pc_call(fn::FlailerSetLanguageID, screen, MONOSTEREO, PC_TEXT_SURROUND);
    else orig(c);
    sub_row_show(screen);
}
void HOOK_RedrawAudioMode__18AudioOptionsScreeni(Ctx &c, void (*orig)(Ctx &)) { audio_mode_word(c, orig, LW(c.r[4].w[0])); }
void HOOK_RedrawAudioMode__14PauseAudioOptsi(Ctx &c, void (*orig)(Ctx &)) { audio_mode_word(c, orig, LW(c.r[4].w[0] + 96)); }

// Left (message 6) or Right: the game's own step, but between its Dolby Pro Logic II and the port's, where its mode stays as it is
static void audio_mode_step(Ctx &c, void (*orig)(Ctx &), u32 redraw)
{
    g_pc_ctx = &c;
    const bool left = c.r[5].w[0] == 6;
    const u32 mode = LW(kAudioMode);
    const int was = g_cfg.surround;
    if (mode == kModeProLogic && was == (left ? 1 : 0)) {
        g_cfg.surround = !was;
        pc_call(redraw, c.r[4].w[0], mode);
        c.r[2].d[0] = 1;                    // (the row has changed: its sound)
    } else {
        g_cfg.surround = left && mode == 0;     // from Mono to the left is the last word, the port's
        orig(c);
    }
    if (g_cfg.surround != was) pc_config_save();
}
void HOOK_ChangeAudioMode__18AudioOptionsScreeni(Ctx &c, void (*orig)(Ctx &)) { audio_mode_step(c, orig, fn::RedrawModeOptions); }
void HOOK_ChangeAudioMode__14PauseAudioOptsi(Ctx &c, void (*orig)(Ctx &)) { audio_mode_step(c, orig, fn::RedrawModePause); }

// the row's help line in Options > Audio: the port's word has its own (under 100 characters in every language: the line's room here)
static void audio_mode_blurb(u32 self, u32 msg, bool was)
{
    const bool now = pc_surround_wanted();
    if (msg == 4 ? !now : now == was) return;
    if (now) blurb_text(self + AUDIO_BLURB, "Sounds behind you play on the rear speakers. Windows must be set to 5.1 or 7.1.");
    else pc_call(fn::BlurbNewText, self + AUDIO_BLURB, pc_call(fn::GetTranslatedString, 150507));     // "Set to match your sound system."
    pc_call(fn::BlurbAnimate, self + AUDIO_BLURB);
}

// Options > Audio: the row under Audio Mode, made as FRONTB loads after the row Master Volume. It is a copy of Audio Mode and its word where
// Jukebox stands, and Jukebox and the two rows after it go one down. The menu takes its rows by their numbers: menu_row_move (below) puts it
// where it is seen, as the screen is made.
static void add_sub_row(u32 project)
{
    const u32 s = find_screen(project, AUDIO_SCREEN);
    const u32 mode = s ? find_object(s, menuitem_hash(8), 1) : 0, word = s ? find_object(s, MONOSTEREO, 1) : 0;
    const u32 below[3] = {s ? find_object(s, menuitem_hash(9), 1) : 0, s ? find_object(s, menuitem_hash(10), 1) : 0, s ? find_object(s, menuitem_hash(11), 1) : 0};
    if (!mode || !word || !below[0] || !below[1] || !below[2] || find_object(s, sub_row_hash(AUDIO_SCREEN), 1)) return;
    const float y = fl(below[0] + 52), step = y - fl(mode + 52);
    const u32 t = clone_object(s, mode, 40), v = clone_object(s, word, 16);
    SW(t + 8, sub_row_hash(AUDIO_SCREEN));
    SW(v + 8, sub_value_hash());
    for (u32 o : {t, v}) SW(o + 12, LW(below[0] + 12)), SW(o + 96, 0);     // (slides in with its place's row; no LanguageID)
    set_fl(v + 52, y + (fl(word + 52) - fl(mode + 52)));
    set_fl(t + 52, y);
    set_text(t, "Subwoofer");
    for (u32 o : below) set_fl(o + 52, fl(o + 52) + step), SB(o + 43, 5);
}

static const int AUDIO_ARROWS = 340;        // its tLeftRightArrowScroll
static const char SUB_BLURB[] = "The low sounds of the game play on the subwoofer as well.";

// The menu's step from `item` by Up or Down (messages 8, 9) goes over the greyed row
static bool sub_row_stepped_over(u32 msg, u32 item)
{
    return !sub_row_live() && ((msg == 9 && item == menuitem_hash(8)) || (msg == 8 && item == menuitem_hash(9)));
}

static void audio_event(Ctx &c, void (*orig)(Ctx &))
{
    u32 self = c.r[4].w[0], msg = c.r[5].w[0], data = c.r[6].w[0];
    u32 item = msg <= 10 ? LW(data) : 0;
    if (msg == 4) audio_mask(self, item);   // (the first highlight: before the game's own handling, above)
    if (item != menuitem_hash(0)) {
        const bool was = pc_surround_wanted();
        orig(c);
        if (msg == 8 && item == menuitem_hash(1)) SW(data + 8, 0);     // the game's list stopped here
        if (item == menuitem_hash(8)) audio_mode_blurb(self, msg, was);
        if (sub_row_stepped_over(msg, item)) {      // the list's mask as many slots as the highlight goes rows
            pc_call(msg == 9 ? fn::ScrollMaskDown : fn::ScrollMaskUp, self + AUDIO_SCROLL);
            g_list_step = 2;
        }
        if (item == sub_row_hash(AUDIO_SCREEN)) {   // the port's row: the game's handler knows nothing of it
            if (msg == 4) {
                blurb_text(self + AUDIO_BLURB, SUB_BLURB);
                pc_call(fn::BlurbAnimate, self + AUDIO_BLURB);
                pc_call(0x24a860, self + AUDIO_ARROWS, sub_value_hash());      // tLeftRightArrowScroll::SetCurrentItem
            } else if (msg == 6 || msg == 7) {
                sub_row_change(AUDIO_SCREEN, msg, data);
            }
        }
        return;
    }
    if (msg == 6 || msg == 7) {
        int v = g_cfg.volume + (msg == 6 ? -10 : 10);
        g_cfg.volume = v < 0 ? 0 : v > 100 ? 100 : v;
        pc_config_save();
        master_show();
        SW(data + 12, msg == 6 ? 1 : 2);
        return;
    }
    if (msg == 1) return;
    orig(c);
    if (msg == 8) SW(data + 8, 1);          // the top of the list
    if (msg == 4) {
        blurb_text(self + AUDIO_BLURB, MASTER_BLURB);
        pc_call(fn::BlurbAnimate, self + AUDIO_BLURB);
    }
}

// ---- Field of view: a row of Pause > Options > Display (pcfov.cpp has the factor) ------------------------------------------
// The pause's Display ("Pause display", 0xcc36fab2, INGAMEB) has twelve rows, MENUITEM_1..12 at 85..422 (about 31 apart), each with
// its word at the right (533, centred), the zebra's bars (WHITE16X16, 30 high) under rows 1, 3 .. 11, its panel down to the line at
// 445: no room for a thirteenth as they stand. So the rows go 337 / 12 apart, and the new one, MENUITEM_13 (the menu takes every
// MENUITEM_0..15 the screen has as it is made), is the last at 422, a bar under it as under every odd row. Its value is a word as
// the other rows have (Narrow, Normal, Wide: the user, 2026-12-11), a copy of row 12's, centred where theirs are. The texts are
// the port's (tr): the view's Normal has a key of its own, 'Normal (view)', the colours' Normal being plural in most languages.
// The game's own handler of this screen (PauseDisplayOpts::MenuCallback, 0x173938) knows no MENUITEM_13: on its highlight it
// gives its arrows and its change's flash the item 0 (no arrows), Left and Right it would answer with no change. So Left and
// Right are taken here before the game sees them (FlailerScreenList::JoyHandler), and while the row is the highlighted one its
// arrows (PauseScreenBase::mLeftRightArrow, +64: tLeftRightArrowScroll::SetCurrentItem, 0x24a860; Animate puts them at the
// item's height and swings them) and its flash (mSelectionChangeAnimation, +32: SetCurrentMenuItem 0x2488d0, ForceStart
// 0x248ad0 on a change) are given the row's word, as the game gives them a row's of its own.
// The copies are freed with the project, as Photo Mode's are (the game checks its heap for a leak as it leaves the race); so are those of
// the pause's Audio (sub_row_add).
static u32 menu_now();
static u32 find_menu_screen(u32 hash);
int pc_fov_step(int percent, int dir);      // pcfov.cpp: the next choice (90, 100, 110), or the same at an end
void pc_fov_changed();                      // pcfov.cpp
static const u32 kPauseDisplay = 0xcc36fab2;
static const u32 kFovValue = 0x46f0b0a3;
static const u32 kPauseDisplayOpts = 0x3358f0 - 21036;     // pPauseDisplayOpts
// each row's word at the right (PauseDisplayOpts::MenuCallback's case 4)
static const u32 kDisplayValues[12] = {0x5b472b16, 0x2e931f1b, 0x55cb09f2, 0x71a78ef4, 0x8b788a68, 0xe8434eb4,
                                       0x5d6c141b, 0x12b1ebd9, 0x5d2a9432, 0xffc3dcd2, 0x2e018745, 0x4aff0df3};
static const float kFovTop = 85.0f, kFovStep = (422.0f - 85.0f) / 12.0f;
static std::vector<std::pair<u32, u32>> g_pause_clones;

static u32 fov_row_hash()
{
    static const u32 h = menuitem_hash(13);
    return h;
}

static void pause_clones_free()
{
    const u32 list = gp() - 22424;
    for (size_t i = 0; i < g_pause_clones.size();) {
        bool alive = false;
        for (u32 p = LW(list); p && p != list && !alive; p = LW(p)) alive = p == g_pause_clones[i].first;
        if (alive) {
            i++;
            continue;
        }
        pc_call(fn::bFree, g_pause_clones[i].second);
        g_pause_clones.erase(g_pause_clones.begin() + (long)i);
    }
}

// the row's word, as the setting is
static void fov_show(u32 s)
{
    const u32 value = s ? find_object(s, kFovValue, 1) : 0;
    if (!value) return;
    pc_call(fn::SetString, value, gstr(tr(g_cfg.fov < 100 ? "Narrow" : g_cfg.fov > 100 ? "Wide" : "Normal (view)")));
    SB(value + 43, 5);
}

static void fov_row_add(u32 project)
{
    const u32 s = find_screen(project, kPauseDisplay);
    if (!s || find_object(s, fov_row_hash(), 1)) return;
    u32 rows[12], values[12];
    float old_y[12];
    for (int k = 0; k < 12; k++) {
        rows[k] = find_object(s, menuitem_hash(k + 1), 1);
        values[k] = find_object(s, kDisplayValues[k], 1);
        if (!rows[k]) return;
        old_y[k] = fl(rows[k] + 52);
    }
    auto new_y = [](int k) { return kFovTop + kFovStep * (float)k; };      // (k from 0)
    // the zebra's bars: each by the row it stands under, the same way under it and as high as a row now is
    u32 bar_proto = 0;
    float bar_off = 0.0f;
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
        if ((s8)LB(o + 40) != 2 || LW(o + 80) != kWhite16 || fl(o + 60) < 1.7f || fl(o + 60) > 2.0f || fl(o + 56) < 20.0f) continue;
        int near = 0;
        for (int k = 1; k < 12; k++)
            if (fabsf(old_y[k] - fl(o + 52)) < fabsf(old_y[near] - fl(o + 52))) near = k;
        const float off = old_y[near] - fl(o + 52);
        set_fl(o + 52, new_y(near) - off);
        set_fl(o + 60, kFovStep / 16.0f);
        SB(o + 43, 5);
        if (!bar_proto) bar_proto = o, bar_off = off;
    }
    for (int k = 0; k < 12; k++) {
        const float d = new_y(k) - old_y[k];
        set_fl(rows[k] + 52, new_y(k)), SB(rows[k] + 43, 5);
        if (values[k]) set_fl(values[k] + 52, fl(values[k] + 52) + d), SB(values[k] + 43, 5);
    }
    const float y = new_y(12);
    const u32 row = clone_object(s, rows[11], 40);
    g_pause_clones.push_back({project, row});
    SW(row + 8, fov_row_hash());
    SW(row + 96, 0);
    set_fl(row + 52, y);
    pc_call(fn::SetString, row, gstr(tr("Field of View")));
    if (values[11]) {
        const u32 v = clone_object(s, values[11], 16);
        g_pause_clones.push_back({project, v});
        SW(v + 8, kFovValue);
        SW(v + 96, 0);
        set_fl(v + 52, y + (fl(values[11] + 52) - new_y(11)));
    }
    if (bar_proto) {
        const u32 b = clone_object(s, bar_proto);
        g_pause_clones.push_back({project, b});
        SW(b + 8, 0);
        set_fl(b + 52, y - bar_off);
    }
    fov_show(s);
    static bool once;
    if (!once) once = true, pc_on_frame([] {
        // the row highlighted: the screen's arrows and change's flash on its word (the game's handler gave them none)
        const u32 menu = menu_now(), opts = LW(kPauseDisplayOpts);
        if (!menu || !opts || LW(menu + 20) != kPauseDisplay || !LW(menu + 8) || LW(LW(menu + 8) + 12) != fov_row_hash()) return;
        if (LW(opts + 64 + 12) == kFovValue) return;
        pc_call(0x24a860, opts + 64, kFovValue);        // tLeftRightArrowScroll::SetCurrentItem
        pc_call(0x2488d0, opts + 32, kFovValue);        // tHighlightAnimation::SetCurrentMenuItem
    });
    fprintf(stderr, "fov: the pause's Display has its Field of View row (13 rows %.1f apart)\n", kFovStep);
}

// ---- Subwoofer in the pause's Audio ----------------------------------------------------------------------------------------
// ("Pause audio", 0x6b321e4e, INGAMEB.) Six rows 31 apart, Audio Mode the last, over a panel (WHITE16X16) that ends at a line under it, with
// free room below: the new row is the seventh, the panel and its line are one row longer, and it has a bar of the zebra under it, as every odd
// row has. Its place in the menu is its number's, the last.
static const u32 kPauseAudio = 0x6b321e4e;
static void sub_row_add(u32 project)
{
    const u32 s = find_screen(project, kPauseAudio);
    const u32 above = s ? find_object(s, menuitem_hash(5), 1) : 0, mode = s ? find_object(s, menuitem_hash(6), 1) : 0, word = s ? find_object(s, MONOSTEREO, 1) : 0;
    if (!above || !mode || !word || find_object(s, sub_row_hash(kPauseAudio), 1)) return;
    const float step = fl(mode + 52) - fl(above + 52), y = fl(mode + 52) + step;
    u32 bar = 0, panel = 0, line = 0;
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
        if ((s8)LB(o + 40) != 2 || fl(o + 56) < 20.0f) continue;
        const float top = fl(o + 52), high = fl(o + 60);
        if (LW(o + 80) == kWhite16 && high > 1.7f && high < 2.0f && fabsf(top - fl(above + 52)) < step / 2) bar = o;      // row 5's
        else if (LW(o + 80) == kWhite16 && high > 10.0f && top > fl(mode + 52) - 8 * step) panel = o;                     // (not the fade over all)
        else if (high < 1.5f && top > fl(mode + 52) && top < y) line = o;
    }
    if (panel) set_fl(panel + 60, fl(panel + 60) + step / 16.0f), SB(panel + 43, 5);
    if (line) set_fl(line + 52, fl(line + 52) + step), SB(line + 43, 5);
    if (bar) {
        const u32 b = clone_object(s, bar);
        g_pause_clones.push_back({project, b});
        set_fl(b + 52, fl(bar + 52) + 2 * step);
    }
    const u32 row = clone_object(s, mode, 40), v = clone_object(s, word, 16);
    for (u32 o : {row, v}) {
        g_pause_clones.push_back({project, o});
        SW(o + 96, 0);
        set_fl(o + 52, fl(o + 52) + step);
    }
    SW(row + 8, sub_row_hash(kPauseAudio));
    SW(v + 8, sub_value_hash());
    pc_call(fn::SetString, row, gstr(tr("Subwoofer")));
    pc_call(fn::SetString, v, gstr(tr(g_cfg.subwoofer ? "On" : "Off")));
}

// PauseAudioOpts::MenuCallback(screen, message, data): the game's handler, and then what it does for its Audio Mode done for this row
void HOOK_MenuCallback__14PauseAudioOpts13ScreenMessageP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0], msg = c.r[5].w[0], data = c.r[6].w[0];
    const bool ours = (msg == 4 || msg == 6 || msg == 7) && LW(data) == sub_row_hash(kPauseAudio);
    orig(c);
    if (!ours) return;
    if (msg == 4) {
        pc_call(0x2488d0, self + 32, sub_value_hash());     // mSelectionChangeAnimation: tHighlightAnimation::SetCurrentMenuItem
        pc_call(0x24a860, self + 64, sub_value_hash());     // mLeftRightArrow: tLeftRightArrowScroll::SetCurrentItem
    } else {
        sub_row_change(kPauseAudio, msg, data);
        pc_call(0x248ad0, self + 32);                       // mSelectionChangeAnimation.ForceStart
    }
}

// The pointer's and a finger's arrows on a row go to the menu's own handler (FlailerMenu::JoyHandler) at once, past the screen
// list's, where the Field of View row takes Left and Right (fov_menu_event): on that row they are the pad's press instead (the user,
// 2026-12-16: "В меню гонки Field of View не меняется нажатиями на стрелки")
static bool fov_row_highlighted(u32 menu)
{
    const u32 cur = menu && LW(menu + 20) == kPauseDisplay ? LW(menu + 8) : 0;
    return cur && LW(cur + 12) == fov_row_hash();
}

// FlailerScreenList::JoyHandler's event (a0 port, a1 event, a2 pressed): Left and Right on the row, taken here
static bool fov_menu_event(Ctx &c)
{
    const u32 menu = menu_now();
    if (!menu || LW(menu + 20) != kPauseDisplay || pc_popup_up() || pc_help_up()) return false;
    const u32 cur = LW(menu + 8);
    if (!cur || LW(cur + 12) != fov_row_hash()) return false;
    const u32 event = c.r[5].w[0], pressed = c.r[6].w[0] & 0xff;
    const bool left = event == 5 || event == 18, right = event == 6 || event == 19;
    if (!left && !right) return false;
    if (const u32 list = c.r[7].w[0]; list && pc_call(0x1e4170, LW(list + 452))) return false;
    if (!pressed) return true;
    // (the game's one pressed event a frame, as photo_menu_event keeps it: a key presses the D-pad and pushes the stick)
    const u32 slot = gp() - 21216 + 4 * (LW(gp() - 21224) ? c.r[4].w[0] : 0);
    if (LW(slot) == LW(gp() - 19580)) return true;
    SW(slot, LW(gp() - 19580));
    const int v = pc_fov_step(g_cfg.fov, left ? -1 : 1);
    if (v == g_cfg.fov) return true;                // (at an end: no sound, as the game's rows have none there)
    g_cfg.fov = v;
    pc_config_save();
    pc_fov_changed();
    fov_show(find_menu_screen(kPauseDisplay));
    if (const u32 opts = LW(kPauseDisplayOpts)) pc_call(0x248ad0, opts + 32);     // mSelectionChangeAnimation.ForceStart
    pc_call(0x16e038, left ? 1 : 2);        // MakeFrontendSound: as the game's rows sound on Left / Right
    return true;
}

// ---- Main Menu: Quit Game ---------------------------------------------------------------
// The bundle has rows 1..3 here (55 apart). The game finds a row by its names: the menu takes
// MENUITEM_n, the slide-in MENUITEM_n_GROUP and MI_n_MASK, the selection a table that already
// lists MI_4_MASK. So the added rows are just their objects, made as FRONTB loads. (The last was "Exit"; the user, 2026-12-27: "it is
// time to change Exit in the main menu to Quit Game".)
// Since the races on the LAN it has two more rows than the game's three: Hot Pursuit, World Racing, Multiplayer, Options, Quit Game. The game orders them by
// their numbers, so Multiplayer has the third's, which was Options, and the hook below gives the game a Select of the fourth as one of its third.
static void add_exit_row(u32 project)
{
    u32 s = find_screen(project, MAIN_MENU_SCREEN);
    u32 item = s ? find_object(s, menuitem_hash(3), 1) : 0;
    u32 mask = s ? find_object(s, pc_hash("MI_3_MASK"), 2) : 0;
    if (!item || !mask || find_object(s, menuitem_hash(4), 1)) return;
    int number = 3;
    for (const char *words : {"Options", "Quit Game"}) {
        const float y = 16.0f + 55.0f * (float)++number;
        const u32 group = pc_hash(("MENUITEM_" + std::to_string(number) + "_GROUP").c_str());
        const u32 text = clone_object(s, item, 40), behind = clone_object(s, mask);
        SW(text + 8, menuitem_hash(number)), SW(behind + 8, mi_mask_hash(number));
        SW(text + 12, group), SW(behind + 12, group);
        set_fl(text + 48, 152.0f);              // as rows 1 and 2 (row 3 is 2 to the right)
        set_fl(text + 52, y), set_fl(behind + 52, y + 2);
        set_text(text, words);
    }
    set_text(item, "Multiplayer");
    // the panel under row 3 (a 16-pixel texture, 113 high) moves under row 5; a thin bar stays
    u32 ol = s + 32;
    for (u32 o = LW(ol); o && o != ol; o = LW(o))
        if (LW(o + 8) == 0xaa5d7d3f && (s8)LB(o + 40) == 2 && fl(o + 60) > 1.0f) {
            u32 panel = clone_object(s, o);
            set_fl(panel + 52, 338.0f);
            set_fl(panel + 60, fl(o + 60) - 110.0f / 16.0f);
            set_fl(o + 60, 10.0f / 16.0f);
            SB(o + 43, 5);
            break;
        }
}

// ---- Challenge: Start Race ----------------------------------------------------------------
// (From the Android port, 2026-12-24, on the user's word.) The user, 2026-12-22: "in the Challenge menu, in both modes, a Start Race button: it takes the place of Players, the other rows go down".
// Challenge (ChallengeScreen: Players, Race Type, Skill Level, Setup; Hot Pursuit and World Racing alike) and You're the Cop
// (BeACopChallengeSetup: Players, Skill Level, Setup) have rows 55 apart and room for one more over the help line. The new row is
// MENUITEM_0, as Audio's Master Volume: the menu takes MENUITEM_0..15 in that order, the slides MENUITEM_0..15_GROUP with their
// MI_n_MASK, so it is the first of all, and the game's rows keep their numbers, which its handlers go by (Players' arrows, the
// second pad). Only its own highlight is unknown to them (start_row_frame), and its Select on You're the Cop (menu_select).
static const u32 kChallengeScreen = 0x2d62cfe2, kBeTheCopScreen = 0xe55f1297;
static const u32 kSetupScreen = 0xd1eadbca;                 // the race's setup behind their Setup, one screen for all five kinds of race
static const char kStartRowBlurb[] = "Choose your car and track, then race.";

static u32 start_row_hash()
{
    static const u32 h = menuitem_hash(0);
    return h;
}
static u32 start_mask_hash()
{
    static const u32 h = pc_hash("MI_0_MASK");
    return h;
}

static void add_start_row(u32 project, u32 screen, int rows)
{
    const u32 s = find_screen(project, screen);
    const u32 item = s ? find_object(s, menuitem_hash(1), 1) : 0, mask = s ? find_object(s, pc_hash("MI_1_MASK"), 2) : 0;
    const u32 below = s ? find_object(s, pc_hash("MI_2_MASK"), 2) : 0;
    if (!item || !mask || !below || find_object(s, start_row_hash(), 1)) return;
    const float step = fl(below + 52) - fl(mask + 52);
    u32 groups[4] = {};                     // each row's text, value, cover and arrows
    for (int k = 0; k < rows && k < 4; k++)
        if (const u32 o = find_object(s, menuitem_hash(k + 1), 1)) groups[k] = LW(o + 12);
    // the new row where Players stands
    const u32 group = pc_hash("MENUITEM_0_GROUP");
    const u32 t = clone_object(s, item, 40);
    SW(t + 8, start_row_hash());
    SW(t + 12, group);
    SW(t + 96, 0);                          // no LanguageID: its own string
    set_text(t, "Start Race");
    const u32 m = clone_object(s, mask);
    SW(m + 8, start_mask_hash());
    SW(m + 12, group);
    // the game's rows one down
    u32 panel = 0;
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
        const bool bitmap = (s8)LB(o + 40) == 2;
        if (bitmap && LW(o + 8) == 0xaa5d7d3f && fl(o + 60) > 1.0f) panel = o;      // BOTTOM_MASK, the high one under the last row
        if (fl(o + 52) > 480.0f || !LW(o + 12) || std::find(groups, groups + 4, LW(o + 12)) == groups + 4) continue;    // (the pulses' texts lie under the screen)
        if (bitmap && LW(o + 8) == 0x6eb9985d) SW(o + 12, group);                   // NONAME, the window's corner: the first row's
        else set_fl(o + 52, fl(o + 52) + step), SB(o + 43, 5);
    }
    // the panel under the last row: a thin bar stays there, as between the others, what is left of it goes under the new last row
    if (panel) {
        const float left = fl(panel + 60) - step / 16.0f;
        if (left > 0.0f) {
            const u32 rest = clone_object(s, panel);
            set_fl(rest + 52, fl(panel + 52) + step);
            set_fl(rest + 60, left);
        }
        set_fl(panel + 60, 10.0f / 16.0f), SB(panel + 43, 5);
    }
}

// the menu's item when Start Race is the highlighted row, 0 when it is not
static u32 start_row_item(u32 menu)
{
    const u32 up = menu ? LW(menu + 20) : 0, item = up == kChallengeScreen || up == kBeTheCopScreen ? LW(menu + 8) : 0;
    return item && LW(item + 12) == start_row_hash() ? item : 0;
}

// Select on a row with a value (Players, Race Type, Skill Level) is Right, the next value, as on the port's own pages (the user, 2026-12-24:
// "only Start Race should lead to the car select, it is more logical"; the game goes there from each of them). Setup's Select is its own.
// The race's setup behind it: the same on each of its rows (issue 112, 2026-12-27; until then Select went on to the cars there, as the
// game has it). The way on is Back, which keeps what was set, and Start Race; so only where that row is (start_rows_there).
static bool start_rows_there()
{
    for (const u32 screen : {kChallengeScreen, kBeTheCopScreen}) {
        const u32 s = find_menu_screen(screen);
        if (!s || !find_object(s, start_row_hash(), 1)) return false;
    }
    return true;
}
static bool start_screen_value(u32 menu)
{
    const u32 up = menu ? LW(menu + 20) : 0, item = up == kChallengeScreen || up == kBeTheCopScreen ? LW(menu + 8) : 0;
    if (up == kSetupScreen) return LW(menu + 8) && start_rows_there();
    if (!item) return false;
    for (int k = 1; k <= (up == kChallengeScreen ? 3 : 2); k++)
        if (LW(item + 12) == menuitem_hash(k)) return true;
    return false;
}

// Select on Start Race is Players' to the game: on to Select Car (Select Car2P with two players) with everything stored, as the game does on
// each of its rows but Setup. ChallengeScreen does that for a row it does not know as well; BeACopChallengeSetup (0x1b758c) would go to a screen
// with no name. The screen changes a few ticks later (tExitScreenAnimation), so the item is still there to be given its number back.
static void menu_select(u32 menu)
{
    const u32 event = start_screen_value(menu) ? 6 : 9;
    const u32 item = start_row_item(menu);
    if (item) SW(item + 12, menuitem_hash(1));
    pc_call(0x16a458, menu, 0, event, 1);
    if (item) SW(item + 12, start_row_hash());
}

// Their Help (F1) is one of two lists of LanguageIDs, up / down, left / right, Select "Advance to Car Select" and Back: World Racing's the
// screen's own, 800003..800006, Hot Pursuit's and You're the Cop's 805000..805003, set by the screens' constructors (SetHelpOverride:
// FlailerScreenList +400) and taken off by their destructors. They differ in where Back leads. Here with two lines in place of the third
// (the user, 2026-12-24: "and change the help"): Select is the next value on a row with one, and only Start Race goes on to the cars.
static void start_row_help(u32 menus)
{
    static u32 lists[2];
    const u32 now = LW(menus + 400);
    if (now && (now == lists[0] || now == lists[1])) return;
    const int hot = now && LW(now) == 805000;
    if (now && !hot) return;                // (a list of someone else's)
    if (!lists[hot]) {
        const u32 first = hot ? 805000 : 800003, lines[] = {first, first + 1, (u32)PC_HELP_NEXT_VALUE, (u32)PC_HELP_START_RACE, first + 3, 0};
        lists[hot] = pc_keep(32);
        for (u32 i = 0; i < 6; i++) SW(lists[hot] + i * 4, lines[i]);
    }
    SW(menus + 400, lists[hot]);
}

// The setup's own Help is its config's list (FlailerScreenConfig +52), one of four, each with "Advance to Car Select" for Select: the next
// value in place of that line. The screen's destructor takes the list off (SetHelpOverride with 0), so it is made anew for each.
static void setup_help(u32 menus)
{
    static u32 list;
    if (LW(menus + 400) || !start_rows_there()) return;
    const u32 node = LW(menus + 412), config = node ? LW(node + 16) : 0, own = config ? LW(config + 52) : 0;
    if (!own) return;
    if (!list) list = pc_keep(32);
    u32 n = 0;
    for (u32 id; n < 7 && (id = LW(own + n * 4)) != 0; n++)
        SW(list + n * 4, id == 800008 || id == 800012 || id == 800016 || id == 800602 ? (u32)PC_HELP_NEXT_VALUE : id);
    SW(list + n * 4, 0);
    SW(menus + 400, list);
}

// The main menu's Help: its own list (up and down, Select) and Exit after it, which Back asks there
static void main_menu_help(u32 menus)
{
    static u32 list;
    const u32 node = LW(menus + 412), config = node ? LW(node + 16) : 0, own = config ? LW(config + 52) : 0;
    if (!own || own == list) return;
    if (!list) list = pc_keep(32);
    u32 n = 0;
    for (u32 id; n < 6 && (id = LW(own + n * 4)) != 0; n++) SW(list + n * 4, id);
    SW(list + n * 4, PC_HELP_EXIT), SW(list + n * 4 + 4, 0);
    SW(config + 52, list);
}

// The row highlighted: what the screens' own handlers do for each of theirs (0x1b64e0, 0x1b7188) and not for this one: no arrows, no
// value's pulse, its cover away, its help line. Both screens have these parts at the same places: the set of the rows' covers +32, the
// help line +180, the value's pulse +652, the arrows +688. Before the screens' tick, so that the first help line is this one, and after it.
static void start_row_frame()
{
    const u32 up = pc_screen_hash();
    if (up == kSetupScreen) setup_help(LW(gp() - 21324));
    if (up == MAIN_MENU_SCREEN) main_menu_help(LW(gp() - 21324));
    if (up != kChallengeScreen && up != kBeTheCopScreen) return;
    const u32 self = LW(gp() - (up == kChallengeScreen ? 18788 : 18784));       // the live ChallengeScreen, BeACopChallengeSetup
    if (!self || LW(self + (up == kChallengeScreen ? 20 : 0)) != up) return;
    start_row_help(LW(gp() - 21324));
    const u32 s = find_menu_screen(up), cover = s ? find_object(s, start_mask_hash(), 2) : 0;
    if (!cover) return;
    const u32 set = self + 32, n = LW(set + 128);
    bool in = false;
    for (u32 i = 0; i < n && i < 16; i++) in |= LW(set + 4 * i) == cover;
    if (!in && n < 16) pc_call(0x16e188, set, cover);                           // SelectionSet::AddItem: once for each screen made
    const u32 menu = menu_now();
    if (!start_row_item(menu)) return;
    if (LW(set + 132) != cover) pc_call(0x16e270, set, start_mask_hash());      // SelectionSet::SetCurrentItem
    if (LW(self + 688 + 12)) pc_call(0x24a860, self + 688, 0);                  // tLeftRightArrowScroll::SetCurrentItem
    if (LW(self + 652 + 4)) pc_call(fn::SetHighlightItem, self + 652, 0);
    if (pc_str(self + 180 + 148) != tr(kStartRowBlurb)) blurb_text(self + 180, kStartRowBlurb);
}

// ---- Back, for the mouse ------------------------------------------------------------------
// The screens that show the help button at the bottom get the back button beside it: its icon and a word, clones of those two. The icon is the
// help character of Triangle, so it shows Esc, B or Triangle by the device (pcplatform.cpp).
static u32 back_text_hash() { return pc_hash("PC_BACK_TEXT"); }

static void add_back_hints(u32 project)
{
    u32 sl = project + 12;
    for (u32 s = LW(sl); s && s != sl; s = LW(s)) {
        if (find_object(s, back_text_hash(), 1)) continue;
        u32 icon = 0, word = 0, ol = s + 32;
        for (u32 o = LW(ol); o && o != ol; o = LW(o)) {
            if ((s8)LB(o + 40) != 1) continue;
            if (LW(o + 96) == 12000) word = o;
            else if (!LW(o + 96) && fl(o + 52) > 400.0f && pc_str(o + 100) == "k") icon = o;
        }
        if (!icon || !word) continue;
        u32 i = clone_object(s, icon);
        SW(i + 8, pc_hash("PC_BACK_ICON"));
        set_fl(i + 48, fl(icon + 48) + 88.0f);
        set_text(i, "j");
        u32 t = clone_object(s, word, 16);      // Back, Tillbaka, Indietro
        SW(t + 8, back_text_hash());
        SW(t + 96, 0);
        set_fl(t + 48, fl(word + 48) + 88.0f);
        set_text(t, LW(s + 8) == MAIN_MENU_SCREEN ? "Exit" : "Back");       // (there it asks to leave the game, as on the first screen)
    }
}

// The jukebox screen's third hint (issue 61; the user, 2026-12-08: "by the Back widget add a button Shuffle On / Off, S on the
// keyboard, Square on the gamepad and its twin on Xbox and the others"; then, the same day: "let Space be the switch on the keyboard
// instead of S", the menus' own key of Square): copies of Back's icon and word. The icon is Square's help character, which shows
// Square or X by the gamepad and Space on the keyboard. The word says the state (pc_shuffle_hint); hints_follow puts it after Back's.
static const u32 JUKEBOX_SCREEN = 0x95b2b627;
static void add_shuffle_hint(u32 project)
{
    const u32 s = find_screen(project, JUKEBOX_SCREEN);
    const u32 icon = s ? find_object(s, pc_hash("PC_BACK_ICON"), 1) : 0, word = s ? find_object(s, back_text_hash(), 1) : 0;
    if (!icon || !word || find_object(s, pc_hash("PC_SHUF_TEXT"), 1)) return;
    const u32 i = clone_object(s, icon);
    SW(i + 8, pc_hash("PC_SHUF_ICON"));
    set_fl(i + 48, fl(icon + 48) + 88.0f);
    set_text(i, "h");
    const u32 t = clone_object(s, word, 40);
    SW(t + 8, pc_hash("PC_SHUF_TEXT"));
    SW(t + 96, 0);
    set_fl(t + 48, fl(word + 48) + 88.0f);
    set_text(t, "Shuffle Off");
}

// A third hint beside Help and Back, on the profiles' screen: the button that deletes. Its icon is a help character of the buttons' font:
// Square's on a gamepad, and on the keyboard the one the sheet paints as the Delete key (pcplatform.cpp, the font's L3, which the menus
// never show). Which of the two is set by the screen as the device changes (pc_delete_hint).
static int g_project_gen;
static void add_delete_hint(u32 project, const std::string &page)
{
    PcPage *pg = pc_find_page(page.c_str());
    u32 s = pg ? find_screen(project, page_hash(*pg)) : 0;
    u32 icon = s ? find_object(s, pc_hash("PC_BACK_ICON"), 1) : 0, word = s ? find_object(s, back_text_hash(), 1) : 0;
    if (!icon || !word || find_object(s, pc_hash("PC_DEL_TEXT"), 1)) return;
    u32 i = clone_object(s, icon);
    SW(i + 8, pc_hash("PC_DEL_ICON"));
    set_fl(i + 48, fl(icon + 48) + 88.0f);
    set_text(i, "3");
    u32 t = clone_object(s, word, 16);
    SW(t + 8, pc_hash("PC_DEL_TEXT"));
    SW(t + 96, 0);
    set_fl(t + 48, fl(word + 48) + 88.0f);
    set_text(t, "Delete");
}

// The layouts' screen with a layout of the player's own on it: the hint of the button that edits it, "<Delete> Edit", at the
// bottom after Help and Back, as far from Back as Back is from Help (the user, 2026-11-25: "move it down by the Back button
// and cut it to just DEL Edit, and for this layout only: on the other layouts this button must not appear"; it was "Press
// <button> to edit" in the bar under the list until then). Two objects, made as FRONTB loads: copies of the screen's own Help
// icon and word (the icon is a character of the buttons' font, here 'u', which pc_paint_buttons paints by the device: the
// Delete key, X, Square). Shown with that layout only (config_edit_hint, from the screen's drawing).
static const u32 CONFIG_SCREEN = 0xb6657464;
static const int kHelpEdit = 801603;        // the port's own LanguageID of that screen's help line for the button (HOOK_GetTranslatedString)
// The port's own hints of a key are the pointer's buttons, as the game's Back and Help are (mouse_frame; the user, 2026-11-25:
// "why can the mouse not open it ... can the same Del be a widget that the mouse presses, as the replay's buttons were
// made?"): "<Delete> Edit" with a layout of the player's own, and "Delete" on the profiles' pages. A click is
// kept here until the one that asks for that key takes it: each has its own, since both ask every frame.
static bool g_mouse_edit, g_mouse_delete;
bool pc_delete_pressed()
{
    const bool key = window_delete_pressed(), mouse = g_mouse_delete;
    g_mouse_delete = false;
    // The port reads this key itself, past the game's filter: with the help up the screen hears only the help's own button, so
    // a press there is read (it is not kept for later) and dropped (issue 77: Square worked under the help).
    if (pc_help_up()) return false;
    return key || mouse;
}
static u32 g_help_icon;                     // the screen's own Help icon, as FRONTB was last loaded
static void add_edit_hint(u32 lay, u32 icon, u32 word)
{
    if (!icon || !word || find_object(lay, pc_hash("PC_EDIT_ICON"), 1)) return;
    // (the place after Back: Back's own icon, if the screen has it by this time, is one step from Help's)
    const u32 back_icon = find_object(lay, pc_hash("PC_BACK_ICON"), 1);
    float step = back_icon ? fl(back_icon + 48) - fl(icon + 48) : 88.0f;
    if (!(step > 40.0f && step < 200.0f)) step = 88.0f;
    const u32 i = clone_object(lay, icon);
    SW(i + 8, pc_hash("PC_EDIT_ICON"));
    set_fl(i + 48, fl(icon + 48) + 2.0f * step);
    pc_call(fn::SetString, i, gstr("u"));
    SB(i + 41, 0);
    const u32 t = clone_object(lay, word, 40);
    SW(t + 8, pc_hash("PC_EDIT_WORD"));
    SW(t + 96, 0);
    set_fl(t + 48, fl(word + 48) + 2.0f * step);
    set_text(t, "Edit");
    SB(t + 41, 0);
}

// The layouts' screen with the modern layout on it: a line in the same bar, "The right stick turns the camera." (the user,
// 2026-11-25: "an info line at the bottom that the right stick is the camera, where the running line is, in its font": the
// camera is no event of the game's, so the list above has no row for it). The bar is the place of the menus' help line, which
// this screen does not use; the line is a copy of that help line's own text object (SCROLLING_TEXT: its font, its size, its
// place in the bar), the screen's own if it has one, else the Options screen's, moved by what the two screens' bars differ
// (SCROLL_TEXT_CLIP); with neither, a copy of the Help word where the "edit" hint stands. Shown from the screen's drawing.
static void add_info_hint(u32 project, u32 lay, u32 help_word)
{
    if (find_object(lay, pc_hash("PC_INFO_TEXT"), 1)) return;
    const u32 text_hash = pc_hash("SCROLLING_TEXT"), clip_hash = pc_hash("SCROLL_TEXT_CLIP");
    u32 src = find_object(lay, text_hash, 1);
    float x = src ? fl(src + 48) : 127.0f, y = src ? fl(src + 52) : 0.0f;
    const char *from = "the screen's own help line";
    if (!src) {
        const u32 other = find_screen(project, OPTIONS_SCREEN);
        src = other ? find_object(other, text_hash, 1) : 0;
        if (src) {
            const u32 here = find_object(lay, clip_hash), there = find_object(other, clip_hash);
            x = fl(src + 48), y = fl(src + 52) + (here && there ? fl(here + 52) - fl(there + 52) : 0.0f);
            from = "the Options screen's help line";
        }
    }
    if (!src && help_word) src = help_word, x = 127.0f, y = fl(help_word + 52) - 84.0f, from = "the Help word";
    if (!src) return;
    const u32 t = clone_object(lay, src, 64);
    SW(t + 8, pc_hash("PC_INFO_TEXT"));
    SW(t + 96, 0);
    // (its colour is the help line's own, the grey of the main menu's running line: the user, 2026-11-25, of the white it
    // was first given, "the same grey as in the main menu". Only a line the file keeps unseen is made seen.)
    if ((LW(t + 92) >> 24) == 0) SW(t + 92, LW(t + 92) | 0x80000000u);
    set_fl(t + 48, x);
    set_fl(t + 52, y);
    set_text(t, "The right stick turns the camera.");
    SB(t + 41, 0);
    fprintf(stderr, "layouts: the modern layout's info line is a copy of %s, at %.0f, %.0f\n", from, x, y);
}

// The hints at the bottom one after another (Help, then the port's Back, then its Delete or Edit): the next one 88 further on, as the
// port first put them (the game's Help to its Back in the layout), or further where a word is longer than that leaves room for: its
// end, a gap, then the next one's icon (the user's pictures of the Russian disc, 2026-12-03: its Help ran under Back's Esc). The
// icon stands before its word as Help's does (30); the width is the game's own measure of the word as it is now.
static const float kHintStep = 88.0f, kHintGap = 14.0f;
static float hint_step(u32 word, float icon_to_word)
{
    const int w = (int)pc_call(fn::ObjectWidth, word);
    return std::max(kHintStep, icon_to_word + (float)(w > 0 && w < 640 ? w : 0) + kHintGap);
}
static void hint_place(u32 icon, u32 word, float word_x)
{
    const float icon_x = word_x - (fl(word + 48) - fl(icon + 48));
    if (fl(word + 48) != word_x) set_fl(word + 48, word_x), SB(word + 43, 4);
    if (fl(icon + 48) != icon_x) set_fl(icon + 48, icon_x), SB(icon + 43, 4);
}
// each frame, on the screens up: Back after Help's word, the layouts' Edit and the jukebox's Shuffle after Back's
static void hints_follow()
{
    static const u32 back_icon_hash = pc_hash("PC_BACK_ICON"), edit_icon_hash = pc_hash("PC_EDIT_ICON"), edit_word_hash = pc_hash("PC_EDIT_WORD");
    static const u32 shuf_icon_hash = pc_hash("PC_SHUF_ICON"), shuf_word_hash = pc_hash("PC_SHUF_TEXT");
    static const u32 next_icon_hash = pc_hash("PC_NEXT_ICON"), next_word_hash = pc_hash("PC_NEXT_TEXT");
    for (u32 i = 0; i < 8; i++) {
        const u32 s = LW(0x2f0a20 + 232 + 4 * i);
        const u32 bi = s ? find_object(s, back_icon_hash, 1) : 0, bw = bi ? find_object(s, back_text_hash(), 1) : 0;
        if (!bw) continue;
        u32 help = 0;
        for (u32 o = LW(s + 32); o && o != s + 32 && !help; o = LW(o))
            if ((s8)LB(o + 40) == 1 && LW(o + 96) == 12000) help = o;
        if (!help) continue;
        const float d = fl(bw + 48) - fl(bi + 48);
        hint_place(bi, bw, fl(help + 48) + hint_step(help, d));
        if (const u32 ei = find_object(s, edit_icon_hash, 1), ew = ei ? find_object(s, edit_word_hash, 1) : 0; ew)
            hint_place(ei, ew, fl(bw + 48) + hint_step(bw, d));
        if (const u32 si = find_object(s, shuf_icon_hash, 1), sw = si ? find_object(s, shuf_word_hash, 1) : 0; sw)
            hint_place(si, sw, fl(bw + 48) + hint_step(bw, d));
        if (const u32 ni = find_object(s, next_icon_hash, 1), nw = ni ? find_object(s, next_word_hash, 1) : 0; nw)
            hint_place(ni, nw, fl(bw + 48) + hint_step(bw, d));
    }
}

// the jukebox screen's Shuffle hint says the state (jukebox.cpp, as the screen draws its list)
void pc_shuffle_hint(bool on)
{
    const u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, JUKEBOX_SCREEN) : 0;
    const u32 word = s ? find_object(s, pc_hash("PC_SHUF_TEXT"), 1) : 0;
    if (!word) return;
    static u32 last_word;
    static int last_on = -1, last_gen = -1;
    if (word == last_word && last_on == (int)on && last_gen == g_project_gen) return;
    last_word = word, last_on = on, last_gen = g_project_gen;
    set_text(word, on ? "Shuffle On" : "Shuffle Off");
}

// Each frame the page is up: cheap when nothing changed. Back is shown or not by the page's shape (the first screen has none), and the
// frontend's objects are made anew, at their first places and texts, each time it loads.

void pc_delete_hint(const char *page, bool pad, bool show, const char *text)
{
    PcPage *pg = pc_find_page(page);
    u32 project = find_project(FRONTB_PROJECT), s = project && pg ? find_screen(project, page_hash(*pg)) : 0;
    if (!s) return;
    u32 icon = find_object(s, pc_hash("PC_DEL_ICON"), 1), word = find_object(s, pc_hash("PC_DEL_TEXT"), 1);
    if (!icon || !word) return;
    static int last_gen = -1, last_pad = -1;
    if (last_gen != g_project_gen || last_pad != (int)pad) {
        last_gen = g_project_gen, last_pad = pad;
        pc_call(fn::SetString, icon, gstr(pad ? "h" : "3"));       // Square's help character; the Delete key's
    }
    static std::string last_text;
    static int last_text_gen = -1;
    if (show && (last_text != text || last_text_gen != g_project_gen)) {
        last_text = text, last_text_gen = g_project_gen;
        set_text(word, text);
    }
    u32 back_icon = find_object(s, pc_hash("PC_BACK_ICON"), 1), back_word = find_object(s, back_text_hash(), 1);
    if (back_icon && back_word) {           // after Back's word (hint_step), or at Back's own place when it is not shown
        const float d = fl(back_word + 48) - fl(back_icon + 48);
        hint_place(icon, word, fl(back_word + 48) + (LB(back_icon + 41) ? hint_step(back_word, d) : 0.0f));
    }
    for (u32 o : {icon, word})
        if ((LB(o + 41) != 0) != show) pc_call(fn::SetVisibility, o, show ? 1 : 0);
}

// ---- hooks -----------------------------------------------------------------------------
// HP2_FLDUMP=<file>: every Flailer project as the port leaves it at load (its own pages and rows in), one line per object. The mod
// manager's Menu screens tab reads it to show the menus as the port draws them.
static void port_edits(u32 tail);

// The HUD's objects get the parts of a wide picture they are put by (native.cpp, native_hud_part) as their file loads: each
// object of a screen the table has (hud_anchors.h, made from the file by tools/recomp/make_hud_anchors.py) is looked up by its
// name's hash and the place the layout gives it, which it still has here, before the game moves anything. Gone with the file.
#include "hud_anchors.h"
static u32 g_hud_project;                   // the project (its hash) whose objects have parts now
static void hud_anchors(u32 project)
{
    int given = 0, objects = 0;
    for (u32 sl = project + 12, s = LW(sl); s && s != sl; s = LW(s)) {
        const u32 screen = LW(s + 8);
        bool known = false;
        for (const HudAnchor &a : kHudAnchors) known = known || a.screen == screen;
        if (!known) continue;
        for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
            objects++;
            const u32 name = LW(o + 8);
            const float x = fl(o + 48), y = fl(o + 52);
            for (const HudAnchor &a : kHudAnchors)
                if (a.screen == screen && a.name == name && std::fabs(a.x - x) < 0.01f && std::fabs(a.y - y) < 0.01f) {
                    const NativeHudPart part{a.k, a.x, a.mid, a.ax, a.ak, a.bx, a.bk, a.kind};
                    native_hud_part(o, &part);
                    given++;
                    break;
                }
        }
    }
    if (!objects) return;
    g_hud_project = LW(project + 8);
    fprintf(stderr, "hud: %d of the %d objects of the HUD's screens have their parts of a wide picture (the rest go by the lines)\n", given, objects);
}

// The jukebox's song window (the chyron: GLOBALB's screen 0x54987eb2, RECORD_LABEL, ARTIST_NAME, SONG_TITLE, RECORD_TITLE and its
// bars CHYRON_BG_1..5) on a wide picture in the menus: part 9, by the left edge (native.cpp, unstretch_2d).
// GLOBALB stays loaded; the parts are cleared with the front end's (free_pages), so they are given again whenever a project loads.
static void chyron_parts()
{
    const u32 list = gp() - 22424;
    int n = 0;
    for (u32 p = LW(list); p && p != list; p = LW(p))
        if (const u32 s = find_screen(p, 0x54987eb2))
            for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) native_menu_part(o, 9.0f), n++;
    static int told;
    if (n && told < 4) told++, fprintf(stderr, "menus: the song window, %d objects by the left edge\n", n);
}

// The Help window (tHelpMenu's screen 0x087cd45c, GLOBALB's too) over the car select and the track select on a wide picture: as their own
// windows (carsel_parts), its bands the same fractions of the screen as on 4:3, its texts with their left ends there at the 4:3 size (the
// release repo's issue #114; the user, 2026-12-27). It had no parts, and there each of its pieces went to an edge or the middle by its own
// place: the window came apart. What slides in is one group of the layout; the grey sheet over the whole screen is not in it and has no
// part. (By the group, not by the places: the window stands off the screen whenever it is away.) Over the other menus and in a race nothing
// reads these two parts. Given again with the song window's.
static void help_parts()
{
    const u32 list = gp() - 22424;
    int n = 0;
    for (u32 p = LW(list); p && p != list; p = LW(p))
        if (const u32 s = find_screen(p, 0x087cd45c))
            for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o))
                if (LW(o + 12) == 0x3c86db48) native_menu_part(o, (s8)LB(o + 40) == 1 ? 3.0f : 2.0f), n++;
    static int told;
    if (n && told < 4) told++, fprintf(stderr, "menus: the Help window over the car and track select, %d objects as one window\n", n);
}

// The song window comes up and goes out by its transparency, half a second each way (the user, 2026-12-25: "Yes, do it"). The game was
// to have it: tNewSongMonitor keeps a feAlphaAnimation (+20) that nothing makes, and at its end Update (0x16be20) still asks whether the
// song is under 0.5 s old, under 4.5 or over it, with nothing done in any of the three; A1.56 has them as empty. What is ours is that the
// change is even, as in the game's other fades (feAlphaAnimation in the track select, the HUD's texts). The window's ten objects are one
// group of the layout, so each fades from its own alpha and by the game's own setters, as feAnimAlphaElement::SetAlphaScale does it.
// A window the loading screen has kept back (pc_loading_no_song) comes up from when it is first seen. After the menus' tick, which has
// moved the monitor (FlailerScreenList +0x1a0: +4 RealTimer at the song's start, a 4000th of a second a unit).
static void song_window_fade(u32 list)
{
    constexpr float kFade = 0.5f, kUp = 5.0f;
    struct Own { u32 object; int alpha[4]; };
    static std::vector<Own> own;            // the objects' alphas as the layout has them
    static float shown = 1;                 // how much of them they have now
    static u32 song, from;                  // the start of the song it is up for; when it came up
    static bool kept_back;
    const u32 start = LW(list + 0x1a0 + 4), now = LW(gp() - 0x4c98);
    const auto seconds = [now](u32 since) { return (float)(s32)(now - since) / 4000.0f; };
    const float t = seconds(start);
    float scale = 1;                        // whole while it is hidden
    if (!start || start == 0x7fffffff || t <= 0 || t >= kUp) {
        kept_back = false, song = 0;
    } else if (pc_loading_screen()) {
        kept_back = true;
    } else {
        if (kept_back || song != start) from = kept_back ? now : start, song = start, kept_back = false;
        scale = std::clamp(std::min(seconds(from), kUp - t) / kFade, 0.0f, 1.0f);
    }
    if (scale == shown) return;
    if (shown == 1) own.clear();            // they have their own alphas now: taken anew, whatever was loaded since
    shown = scale;
    const u32 projects = gp() - 22424;
    for (u32 p = LW(projects); p && p != projects; p = LW(p)) {
        const u32 s = find_screen(p, 0x54987eb2);
        if (!s) continue;
        for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
            const int type = (s8)LB(o + 40);
            if (type != 1 && type != 2) continue;
            auto it = std::find_if(own.begin(), own.end(), [o](const Own &e) { return e.object == o; });
            if (it == own.end()) {
                Own e{o, {}};
                for (u32 i = 0; i < 4; i++) e.alpha[i] = (int)(LW(type == 1 ? o + 0x5c : o + 0x58 + 4 * i) >> 24);
                it = own.insert(own.end(), e);
            }
            if (type == 1) pc_call(0x140ed0, o, (u32)(int)(it->alpha[0] * scale));                              // FlailerTextChunk::SetAlpha
            else for (u32 i = 0; i < 4; i++) pc_call(0x1411d8, o, (u32)(int)(it->alpha[i] * scale), i);         // FlailerBitmapChunk::SetAlpha
        }
    }
}

// The race's results screens (INGAMEB: Race Results, the lap times, the stats and the rest after a finish) have two hints at the
// bottom left, PREVIOUS ("Previous", LanguageID 200150, Triangle: the screen before, hidden on the first) at 24, 404 and NEXT ("Next",
// 200151, Cross: the next screen) at 24, 427 of 640 x 480. Their icons are the keys' caps now, taller than the PS2's buttons, and
// at 23 apart the two caps touched: 3 further apart each (the user, 2026-12-01: "previous and next are too close to each other,
// a little more distance between them so that they look consistent"). Moved as their file loads, before anything draws them.
// Then Next a further 6.5 down (the user, 2026-12-11: "move Next as far from the red line as Previous"): on his picture, 1078 high,
// the red line's middle at 975, Previous's capitals ending 25 above it and Next's beginning 11 under it; 6.5 of 480 is 14.6 of 1078.
static const int kHintPrevious = 200150, kHintNext = 200151;
static u32 c2p_hash(int player, int which);         // (the two players' car select's own Next, add_carsel2p_hints)
static const float kHintNextY = 436.5f;
static void results_hints(u32 project)
{
    int moved = 0;
    for (u32 sl = project + 12, s = LW(sl); s && s != sl; s = LW(s))
        for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
            if ((s8)LB(o + 40) != 1) continue;
            const u32 id = LW(o + 96);
            const float y = fl(o + 52);
            if (id == kHintPrevious && std::fabs(y - 404.0f) < 0.01f) set_fl(o + 52, 401.0f), SB(o + 43, 5), moved++;
            if (id == kHintNext && std::fabs(y - 427.0f) < 0.01f && LW(o + 8) != c2p_hash(0, 1) && LW(o + 8) != c2p_hash(1, 1)) set_fl(o + 52, kHintNextY), SB(o + 43, 5), moved++;
        }
    static int told;
    if (moved && told < 2) told++, fprintf(stderr, "menus: the results screens' Previous and Next further apart, %d hints\n", moved);
}

// An object of the HUD's put elsewhere than the layout has it, as its file loads: its part of a wide picture, given by the layout's
// place (hud_anchors), is given again at the new one, so it stays with what stands round it.
static void hud_put(u32 screen, u32 o, float x, float y)
{
    const float was_x = fl(o + 48), was_y = fl(o + 52);
    set_fl(o + 48, x);
    set_fl(o + 52, y);
    SB(o + 43, 5);
    const u32 name = LW(o + 8);
    for (const HudAnchor &a : kHudAnchors)
        if (a.screen == screen && a.name == name && std::fabs(a.x - was_x) < 0.01f && std::fabs(a.y - was_y) < 0.01f) {
            const NativeHudPart part{a.k, x, a.mid + (x - was_x), a.ax, a.ak, a.bx, a.bk, a.kind};
            native_hud_part(o, &part);
            break;
        }
}

// Be The Cop's pursuit panel: five lights, the chased car's damage (the game only colours them, 0xff000070 lit and 0xff000020 dark,
// r95 player.cpp:2431, and never moves them), in the five windows of the panel under them. The panel, DAMAGE_BUSTS_BG (on the two
// players' screens its copy _2, the same windows), is 176 x 16 texels with windows of 11 x 11, 16 apart from texel 4, rows 3..13.
// A light is WHITE16X16 at 0.8: 12 x 12 (RenderSingleFlailerBitmap truncates 16 * 0.8). The layout has them where its artist put
// them, 16, 17, 16, 16 apart and one unit high, on the one player's screen four over the panel and the second under it (its layer
// 5, the panel's 4), so on a sharp picture they stood across the windows' edges, each its own way. The user, 2026-12-11: "can the
// squares above the helicopter be fitted exactly into the gaps?", and after the cause: under the panel, filling each window, lit
// on the new place and not the old. What shows of a window: the game's UVs come half a texel in at each end (176 texels over 176
// units as 175 steps, 16 over 16 as 15), and the filtered edge reaches the middles of the dark texels round it, so 12.07 x 12.8
// units about panel + ((9 + 16 k) * 176 / 175, 8 * 16 / 15). Each light is put 12 x 13 (0.8125: 16 * it is 13, whole) with its
// middle there, under the panel (layer 5 as the second's on the one player's screen; the two players' are under it already): the
// red fills the window out to the edge, the edge alike on all four sides, five alike, whatever the colour. Lit or dark it is the
// same object, so it lights where it stands now. Its part of a wide picture (hud_anchors, by the layout's place) is given again
// at the new place, so it goes with the panel. Only the layout's own (a moved one is left as it is). Moved as their file loads.
static void cop_damage_lights(u32 project)
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return;
    struct Panel { u32 screen; float x, y, light_x[5], light_y; };
    static const Panel kPanels[] = {
        {0xf1f1f8e5, 444.0f, 23.0f, {448.0f, 464.0f, 481.0f, 497.0f, 513.0f}, 25.0f},       // one player
        {0xa8eb7af0, 443.0f, 21.0f, {446.0f, 463.0f, 479.0f, 495.0f, 511.0f}, 24.0f},       // two players: the top
        {0x6283be92, 448.0f, 248.0f, {452.0f, 469.0f, 485.0f, 501.0f, 517.0f}, 250.0f},     // and the bottom
    };
    const u32 kPanelSheet = 0x38faebf6, kPanelSheet2 = 0x6365cde7, kWhite = 0xe2a5c626;    // DAMAGE_BUSTS_BG(_2), WHITE16X16
    auto same = [](float a, float b) { return std::fabs(a - b) < 0.001f; };
    int moved = 0;
    for (u32 sl = project + 12, s = LW(sl); s && s != sl; s = LW(s)) {
        const u32 screen = LW(s + 8);
        const Panel *pn = nullptr;
        for (const Panel &p : kPanels)
            if (p.screen == screen) pn = &p;
        if (!pn) continue;
        u32 panel = 0, light[5] = {};
        for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
            if ((s8)LB(o + 40) != 2) continue;
            const std::string nm = pc_str(o + 16);
            const float x = fl(o + 48), y = fl(o + 52);
            if (nm == "DAMAGE_BUSTS_BG" && same(x, pn->x) && same(y, pn->y) && (LW(o + 80) == kPanelSheet || LW(o + 80) == kPanelSheet2) &&
                same(fl(o + 56), 1.0f) && same(fl(o + 60), 1.0f))
                panel = o;
            else if (nm.size() == 13 && nm.compare(0, 12, "DAMAGE_LIGHT") == 0 && nm[12] >= '1' && nm[12] <= '5') {
                const int k = nm[12] - '1';
                if (same(x, pn->light_x[k]) && same(y, pn->light_y) && LW(o + 80) == kWhite && same(fl(o + 56), 0.8f) && same(fl(o + 60), 0.8f))
                    light[k] = o;
            }
        }
        const s8 panel_z = panel ? (s8)LB(panel + 42) : (s8)-1;
        if (panel_z < 0 || panel_z > 14) continue;     // (layers 0..15 draw from 15 down: under the panel is above its number)
        for (int k = 0; k < 5; k++) {
            const u32 o = light[k];
            if (!o) continue;
            set_fl(o + 60, 0.8125f);
            if ((s8)LB(o + 42) <= panel_z) SB(o + 42, (u8)(panel_z + 1));
            hud_put(screen, o, pn->x + (float)(9 + 16 * k) * 176.0f / 175.0f - 6.0f, pn->y + 8.0f * 16.0f / 15.0f - 6.5f);
            moved++;
        }
    }
    static int told;
    if (moved && told < 2) told++, fprintf(stderr, "hud: the pursuit panel's damage lights in its windows, %d lights\n", moved);
}

// The race's rows and the radar detector, evened (the release repo's issue #84; the user, 2026-12-24). The layout has them a unit or
// two out, unseen in the PS2's 512 x 448, two to three pixels each at 1080. What the artists meant is in the two players' screens:
// a row's text 2 above its box, the radar's lights in the middle of theirs and that by the middle of the screen (319), the pursuit
// strip's dark part beginning where the boxes do. So, on the one player's screen:
// - the titles Lap, Record, Current, the lap counter and the names of places 1, 3 and 4 a unit down (they stood 3 above their boxes,
//   the times, the numbers and the second name 2), Lap and the counter by the right edges of the rows under them;
// - the radar's box 2 to the right and 16 high as theirs (it was 17), its twelve lights 3 to the right: 13 free on either side of the
//   ten, 3 above and below;
// - the strip and its three crosses 1.5 to the right. PURSUIT_BACKGROUND's first four texels are clear, so what shows of it begins 3.5
//   units in (its UVs are half a texel in at each end) and stood 1.5 out of the boxes, which begin at 444. Its copies for the top row and
//   for the cop's scenes go the same way, so the strip is one picture wherever it is. The stars and their half stay.
// On the two players' own: the upper Lap a unit down, the lower time's difference a unit up. The places the game takes from here (the
// radar's height with and without the mirror, the strip's in a scene, the stars') keep their heights, so its own moves go as they did.
// A group goes only whole and only from the disc's places: a mod's own layout is left as it is. Moved as their file loads.
static void hud_rows(u32 project)
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return;
    struct Piece { const char *name; float x, y, dx, dy; };
    int moved = 0;
    for (u32 sl = project + 12, s = LW(sl); s && s != sl; s = LW(s)) {
        const u32 screen = LW(s + 8);
        auto shift = [&](std::initializer_list<Piece> group) {
            std::vector<u32> found;
            for (const Piece &p : group) {
                const u32 o = find_object(s, pc_hash(p.name));
                if (!o || std::fabs(fl(o + 48) - p.x) > 0.01f || std::fabs(fl(o + 52) - p.y) > 0.01f) return false;
                found.push_back(o);
            }
            size_t i = 0;
            for (const Piece &p : group) hud_put(screen, found[i++], p.x + p.dx, p.y + p.dy), moved++;
            return true;
        };
        if (screen == 0xf1f1f8e5) {                     // one player
            shift({{"TIME_TITLE_1", 525, 21, -2, 1}, {"TIME_TITLE_2", 523, 40, 0, 1}, {"TIME_TITLE_3", 523, 59, 0, 1}, {"LAP_COUNTER", 613, 21, 1, 1}});
            shift({{"LIVE_SPLIT_STATUS1", 48, 103, 0, 1}, {"LIVE_SPLIT_STATUS3", 48, 148, 0, 1}, {"LIVE_SPLIT_STATUS4", 48, 167, 0, 1}});
            if (shift({{"RADAR_BG", 220, 88, 2, 0}, {"RADAR_LIGHT1", 232, 91, 3, 0}, {"RADAR_LIGHT2", 249, 91, 3, 0}, {"RADAR_LIGHT3", 266, 91, 3, 0},
                       {"RADAR_LIGHT4", 283, 91, 3, 0}, {"RADAR_LIGHT5", 300, 91, 3, 0}, {"RADAR_LIGHT6", 317, 91, 3, 0}, {"RADAR_LIGHT7", 334, 91, 3, 0},
                       {"RADAR_LIGHT8", 351, 91, 3, 0}, {"RADAR_LIGHT9", 368, 91, 3, 0}, {"RADAR_LIGHT10", 385, 91, 3, 0}, {"RADAR_LIGHT11", 368, 91, 3, 0},
                       {"RADAR_LIGHT12", 385, 91, 3, 0}}))
                set_fl(find_object(s, pc_hash("RADAR_BG")) + 60, 1.0f);
            shift({{"PURSUIT_STAR", 439, 81, 1.5f, 0}, {"PURSUIT_X_1", 475, 81, 1.5f, 0}, {"PURSUIT_X_2", 491, 81, 1.5f, 0}, {"PURSUIT_X_3", 507, 81, 1.5f, 0}});
            shift({{"PURSUIT_STAR_HI", 439, 25, 1.5f, 0}, {"PURSUIT_X_HI_1", 475, 25, 1.5f, 0}, {"PURSUIT_X_HI_2", 491, 25, 1.5f, 0}, {"PURSUIT_X_HI_3", 507, 25, 1.5f, 0}});
            shift({{"PURSUIT_STAR_NIS", 439, 98, 1.5f, 0}, {"PURSUIT_X_NIS_1", 475, 98, 1.5f, 0}, {"PURSUIT_X_NIS_2", 491, 98, 1.5f, 0}, {"PURSUIT_X_NIS_3", 507, 98, 1.5f, 0}});
        } else if (screen == 0xa8eb7af0) {              // two players: the top
            shift({{"TIME_TITLE_1", 453, 32, 0, 1}});
        } else if (screen == 0x6283be92) {              // and the bottom
            shift({{"DELTA_TIME", 618, 285, 0, -1}});
        }
    }
    static int told;
    if (moved && told < 2) told++, fprintf(stderr, "hud: the race's rows and the radar evened, %d objects\n", moved);
}

// The End Race menu's stripes, evened (the release repo's issue #117; the user, 2026-12-27: "make the stripes even": six alike over the
// whole panel, the panel and its lines as they are). The screen (0x1a64e903: Race Over, Event Over) is the pause's panel cut from seven rows
// to six. The pause's dark bars stand first and last, with light edges of 12 and 10 over and under them; here the sixth row is a light
// stripe and ran into the light edge under it: 12 units over Next Race against 37 at the bottom, the others 30 and 32. So the panel (157, 203
// high: what shows between the red line and the white one) is six stripes of a sixth each. A bar's height is cut to whole units as it is drawn
// (RenderSingleFlailerBitmap: 16 x its scale), so a dark one is 34 and a light one 33 2/3. The texts go a sixth apart, their capitals'
// middle (16.35 under a text's place at 0.75, by the issue's picture) in the middle of each stripe; they were 30 to 32 apart, the last two
// a unit or two too high. The highlight's flare is a copy of the row's text and the pointer goes by its place, so both follow. With fewer
// rows the stripes under them stand empty, as before. Only the disc's own places, all or none: a mod's layout is left as it is.
// Moved as their file loads.
static void end_race_stripes(u32 project)
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return;
    const u32 s = find_screen(project, 0x1a64e903);
    if (!s) return;
    constexpr u32 kSheet = 0xe2a5c626;                  // WHITE16X16: the panel's and the bars' texture
    constexpr float kTop = 157.0f, kHigh = 203.0f, kStep = kHigh / 6, kDark = 34.0f, kCapital = 16.35f;
    static const float kBars[3] = {169, 231, 293}, kRows[6] = {168, 199, 231, 262, 292, 322};
    auto same = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    u32 panel = 0, bars[3] = {}, rows[6] = {};
    for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
        if ((s8)LB(o + 40) != 2 || LW(o + 80) != kSheet || !same(fl(o + 48), 163)) continue;
        if (same(fl(o + 52), kTop) && (int)(16 * fl(o + 60)) == (int)kHigh) panel = o;
        for (int i = 0; i < 3; i++)
            if (same(fl(o + 52), kBars[i]) && same(fl(o + 60), 1.875f)) bars[i] = o;
    }
    for (int i = 0; i < 6; i++) {
        const u32 o = find_object(s, menuitem_hash(i + 1), 1);
        if (o && same(fl(o + 52), kRows[i]) && same(fl(o + 60), 0.75f)) rows[i] = o;
    }
    if (!panel) return;
    for (u32 o : bars) if (!o) return;
    for (u32 o : rows) if (!o) return;
    const float light = (kHigh - 3 * kDark) / 3;
    for (int i = 0; i < 3; i++) {
        set_fl(bars[i] + 52, kTop + (float)i * (kDark + light));
        set_fl(bars[i] + 60, kDark / 16);
        SB(bars[i] + 43, 5);
    }
    for (int i = 0; i < 6; i++) set_fl(rows[i] + 52, kTop + ((float)i + 0.5f) * kStep - kCapital), SB(rows[i] + 43, 5);
    static int told;
    if (told < 2) told++, fprintf(stderr, "menus: the End Race menu's six stripes even\n");
}

// The race windows' strips on one left edge (the release repo's issue #130; the user, 2026-12-27: "all the windows in the race"). A window is a
// header, a red line, a panel with dark bars and a white line, all as wide as each other, and in five of them the layout has some of these a
// unit aside: the pause's header at 171 with all the rest at 170, bars of its Options and Display at 171 and 169 and their headers' backs at
// 171, two bars of its Audio at 63 for 62, the question's lines at 89 for 88. On the PS2 that was less than a pixel and the pause ran past the
// right edge; at 1080 a unit is 2.25 pixels, and the pause stands in the middle with both its ends in sight. (On a wide picture the Audio's and
// the question's run from edge to edge: wide_rules.inc's bands; there it showed on 4:3 alone.) Each is put on its window's edge, nothing
// else of it changed. A window goes only whole and only from the disc's places: a mod's own layout is left as it is, and so is the menus'
// question, the same screen number with its lines right. Moved as their file loads, before center_pause_menu and the rows added here, whose
// bar is a copy of one of these.
static void race_window_edges(u32 project)
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return;
    constexpr u32 kHeader = 0xc5a905af, kRed = 0x9d8cef61, kWhiteLine = 0xe5f201a7, kSheet = 0xe2a5c626;     // (the last: WHITE16X16)
    struct Strip { u32 texture; float x, y; };
    struct Window { u32 screen; float left, panel_y; std::vector<Strip> aside; };
    static const Window kWindows[] = {
        {PAUSE_SCREEN, 170, 140, {{kHeader, 171, 99}}},
        {0x2b5a03a8, 170, 107, {{kSheet, 171, 70}, {kSheet, 171, 179}, {kSheet, 169, 303}}},                      // Options
        {0xcc36fab2, 170, 69, {{kSheet, 171, 32}, {kSheet, 171, 141}, {kSheet, 169, 265}, {kSheet, 171, 387}}},   // Display
        {0x6b321e4e, 62, 161, {{kSheet, 63, 178}, {kSheet, 63, 240}}},                                            // Audio
        {0x037f3133, 88, 171, {{kRed, 89, 166}, {kWhiteLine, 89, 323}}},                                          // a question
    };
    auto same = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    int moved = 0;
    for (const Window &w : kWindows) {
        const u32 s = find_screen(project, w.screen);
        if (!s) continue;
        auto strip_at = [&](u32 texture, float x, float y) {
            for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o))
                if ((s8)LB(o + 40) == 2 && LW(o + 80) == texture && same(fl(o + 48), x) && same(fl(o + 52), y)) return o;
            return 0u;
        };
        std::vector<u32> found;
        for (const Strip &a : w.aside)
            if (const u32 o = strip_at(a.texture, a.x, a.y)) found.push_back(o);
        if (found.size() != w.aside.size() || !strip_at(kSheet, w.left, w.panel_y)) continue;
        for (u32 o : found) set_fl(o + 48, w.left), SB(o + 43, 5), moved++;
    }
    static int told;
    if (moved && told < 2) told++, fprintf(stderr, "menus: the race windows' strips on one edge, %d moved\n", moved);
}

// ---- the LAN's notices ----------------------------------------------------------------------------------------------------------------
// In a race who left, who paused and the time left to finish; on the lobby's pages and over the loading screen what they wait for and what the host
// says: rows by the game's own interface (the user, 2026-12-29: "a short notice at the top of the game, drawn by the game's own UI"; of the four looks
// shown, the lap table's: a dark stripe, the name in orange, the words in white; 2026-12-30: "redo them as we did in the race, I want one and the
// same UI here"). race_notices.h says which rows there are and where; here each is three objects. They are copies out of GLOBALB, which is loaded as the
// game starts and stays: a white square of the jukebox's window and a line of its text screen, whose font and picture the race's lap table has
// too, so the letters, the languages' fonts and the x4 sheets are the HUD's own. So one screen serves the menus, the loading and the race.
// In a race the first row's stripe is 10 under the mirror, or, with no mirror up, where the lap table's first is; the split time's two lines and
// the wrong way sign, which the game shows there itself, are left free. On the pages the rows stand between the help line and the hints, on the
// loading screen under its word. On a wide picture they are the middle's.
struct NoticeObjects {
    u32 plate = 0, who = 0, words = 0;
    uint32_t id = 0;                        // the row they show (NoticeRow::id), and its text
    std::string text;
    float scale = 1, wide = 0, words_at = 0;
};
struct NoticeScreen {
    u32 screen = 0;
    u32 hud_project = 0, hud = 0, split[2] = {}, wrong_way = 0;         // the race's, while it is there
    NoticeObjects row[NoticeRows::kMost];
    NoticeRows rows;
    std::string line;
    std::vector<std::string> news;
    PcNoticePlace place = NOTICES_ON_PAGES;
};
static NoticeScreen g_notice;
static u32 g_player;                        // the first player's Player, every frame (HOOK_DetermineInputMode)

static u32 notices_hash()
{
    static const u32 h = pc_hash("PC_LAN_NOTICES");
    return h;
}

static void notices_add(u32 project)
{
    if (g_notice.screen) return;
    const u32 from = find_screen(project, 0xd1d43ff1), window = find_screen(project, 0x54987eb2);       // the game's ScreenPrintf; the jukebox's window
    if (!from || !window) return;
    u32 words = 0, plate = 0;
    for (u32 ol = from + 32, o = LW(ol); o && o != ol && !words; o = LW(o)) if ((s8)LB(o + 40) == 1) words = o;
    for (u32 ol = window + 32, o = LW(ol); o && o != ol && !plate; o = LW(o)) if ((s8)LB(o + 40) == 2 && LW(o + 80) == 0xe2a5c626) plate = o;       // WHITE16X16
    if (!words || !plate) return;
    const u32 s = galloc(40);
    if (!s) return;
    g_notice.screen = s;
    memcpy(host(s), host(from), 40);
    SW(s + 8, notices_hash());
    SW(s + 20, 0);                          // no background screen
    SH(s + 28, 0);
    SH(s + 30, 1);                          // hidden until there is a row
    SW(s + 32, s + 32);
    SW(s + 36, s + 32);
    list_append(project + 12, s);
    for (NoticeObjects &r : g_notice.row) {
        r.plate = clone_object(s, plate), r.who = clone_object(s, words, 32), r.words = clone_object(s, words, 96);
        for (u32 o : {r.plate, r.who, r.words}) {
            SW(o + 8, 0), SW(o + 12, 0);    // no name and no group: nothing of the game's finds them
            SB(o + 41, 0);
            SB(o + 42, o == r.plate ? 1 : 0);           // the nearest layers
        }
        for (u32 o : {r.who, r.words}) {
            SW(o + 88, 0);                  // from the left end, no digits of one width
            SW(o + 96, 0);                  // no LanguageID: its own string
        }
    }
    fprintf(stderr, "lan: the notices have their %zu rows\n", NoticeRows::kMost);
}
// the race's own screen came: what of it the rows keep clear of
static void notices_hud(u32 project)
{
    NoticeScreen &n = g_notice;
    const u32 hud = find_screen(project, 0xf1f1f8e5);           // the one player's HUD
    if (!hud || !n.screen) return;
    n.hud_project = LW(project + 8), n.hud = hud;
    n.split[0] = find_object(hud, pc_hash("RUNNING_SPLIT_TIME"), 1), n.split[1] = find_object(hud, pc_hash("COMPARISON_SPLIT_TIME"), 1);
    n.wrong_way = find_object(hud, pc_hash("WRONG_WAY_IMAGE"), 2);
    const NativeHudPart middle{0.5f, 320.0f, 320.0f, 0, 0, 0, 0, 1};
    for (const NoticeObjects &r : n.row)
        for (u32 o : {r.plate, r.who, r.words}) native_hud_part(o, &middle);
}
static void notices_hud_gone()              // after a file was let go: was it that one?
{
    if (!g_notice.hud || find_project(g_notice.hud_project)) return;
    g_notice.hud_project = g_notice.hud = g_notice.wrong_way = 0, g_notice.split[0] = g_notice.split[1] = 0;
}

void pc_notices(const std::string &line, const std::vector<std::string> &news, PcNoticePlace place)
{
    g_notice.line = line, g_notice.news = news, g_notice.place = place;
}

// an object's place, size and colour; made anew by the game only when one of them is another
static void notice_put(u32 o, float x, float y, float sx, float sy, u32 colour)
{
    const u32 first = (s8)LB(o + 40) == 1 ? 92 : 88, corners = first == 92 ? 1 : 4;      // a text's colour; a picture's four
    if (fl(o + 48) != x || fl(o + 52) != y || fl(o + 56) != sx || fl(o + 60) != sy || LW(o + first) != colour) {
        set_fl(o + 48, x), set_fl(o + 52, y), set_fl(o + 56, sx), set_fl(o + 60, sy);
        for (u32 i = 0; i < corners; i++) SW(o + first + 4 * i, colour);
        SB(o + 43, 5);
    }
    SB(o + 41, 1);
}

static void notices_frame()
{
    constexpr float kUnderMirror = 99, kNoMirror = 24, kOnPages = 387, kLoading = 324, kPad = 10, kSpace = 7;
    static std::chrono::steady_clock::time_point last;
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::min(std::chrono::duration<float>(now - last).count(), 0.1f);
    last = now;
    NoticeScreen &n = g_notice;
    if (!n.screen) return;
    const bool of_race = n.place == NOTICES_IN_RACE;
    std::vector<NoticeBlock> taken;
    if (of_race && n.hud && LH(n.hud + 30) == 0) {              // the HUD is up
        for (u32 o : n.split)
            if (o && LB(o + 41) == 1) taken.push_back({fl(o + 52) + 2, fl(o + 52) + 19});
        if (const u32 o = n.wrong_way; o && LB(o + 41) == 1 && fl(o + 48) > 200.0f)      // (it parks at the left)
            taken.push_back({fl(o + 52), fl(o + 52) + (float)pc_call(0x1405e0, o)});     // FlailerObjectChunk::GetHeight
    }
    const bool mirror = pc_racing() && g_player && (LW(g_player + 768) & 0x1000);         // Player::CurrentHudFeatures
    n.rows.frame(n.line, n.news, taken, !of_race ? n.place == NOTICES_LOADING ? kLoading : kOnPages : mirror ? kUnderMirror : kNoMirror, dt);
    bool used[NoticeRows::kMost] = {};
    for (const NoticeRow &r : n.rows.rows) {
        NoticeObjects &o = n.row[r.slot];
        used[r.slot] = true;
        const NoticeWords w = notice_words(r.text);
        if (o.id != r.id || o.text != r.text) {
            float who = 0;
            if (!w.who.empty()) {
                set_fl(o.who + 56, 1.0f);
                pc_call(fn::SetString, o.who, gstr(w.who));
                who = (float)pc_call(fn::ObjectWidth, o.who) + kSpace;
            }
            set_fl(o.words + 56, 1.0f);
            pc_call(fn::SetString, o.words, gstr(w.words));
            const float all = who + (float)pc_call(fn::ObjectWidth, o.words);
            // in a race as wide as leaves the lap table free where that is near the middle: on 4:3 it begins at 444
            const float most = !of_race ? 500.0f : native_narrow() < 1.0f && !g_cfg.hud_43 ? 300.0f : 248.0f;
            o.scale = std::min(1.0f, (most - 2 * kPad) / std::max(all, 1.0f));
            o.words_at = who * o.scale;
            const float wide = std::ceil(all * o.scale) + 2 * kPad;
            o.wide = o.id == r.id ? std::max(o.wide, wide) : wide;      // the seconds are not all as wide: the stripe and the words stand still
            o.id = r.id, o.text = r.text;
        }
        const float x = std::floor(320.0f - o.wide / 2), y = r.y - 2.0f + 10.0f * (1.0f - o.scale);      // (a text begins 2 over its stripe, as the table's)
        notice_put(o.plate, x, r.y, o.wide / 16.0f, 1.063f, (u32)(0x78 * r.shown) << 24);
        notice_put(o.words, x + kPad + o.words_at, y, o.scale, o.scale, (u32)(0x80 * r.shown) << 24 | 0x808080u);
        if (!w.who.empty()) notice_put(o.who, x + kPad, y, o.scale, o.scale, (u32)(0x80 * r.shown) << 24 | 0x306086u);
        else SB(o.who + 41, 0);
    }
    for (size_t i = 0; i < NoticeRows::kMost; i++)
        if (!used[i])
            for (u32 o : {n.row[i].plate, n.row[i].who, n.row[i].words}) SB(o + 41, 0);
    const bool any = !n.rows.rows.empty();
    if (any != (LH(n.screen + 30) == 0)) pc_call(0x16eb68, notices_hash(), any ? 0 : 1);             // FlailerSetScreenVisibility
}

static void on_project_loaded(u32 tail)
{
    port_edits(tail);
    results_hints(tail);
    chyron_parts();
    help_parts();
    hud_anchors(tail);
    cop_damage_lights(tail);
    hud_rows(tail);
    end_race_stripes(tail);
    race_window_edges(tail);
    notices_add(tail);
    notices_hud(tail);
    if (const char *path = getenv("HP2_FLDUMP"))
        if (FILE *f = fopen(path, "a")) {
            dump_project(f, tail);
            fclose(f);
        }
}

// ---- Controller (the game's "Joystick PreConfig" screen): Select Device ------------------------------------------------
// The user, 2026-11-23: "add Select Device between Configuration and Calibration, a selector of which gamepad is player 1's
// or 2's; change the distances between the rows so that all of it fits one screen". The screen (JOYSTICK_PRECONFIG, 0x8bd5060b)
// has three rows a player in the bundle: MENUITEM_1..3 and 4..6, each with its MI_n_MASK (27 pixels) and a dark bar under it
// (BOTTOM_MASK, seven of them: 10 pixels between rows, the whole fourth cell between the players, 20 at the end), 37 apart,
// over the film's panel 73..341. The menu takes every MENUITEM_n the screen has, so the two new rows are just their objects,
// made as FRONTB loads like the main menu's Exit: MENUITEM_7 and _8 with MI_7_MASK and MI_8_MASK, and a text for the gamepad's
// name (a copy of the vibration's On / Off). Eight rows of 27 with 4 between them and 15 between the players fill the same
// panel. The layout was drawn before it was built, by ModManager's renderer (work/nshots/controller).
//
// The menu goes through its rows by their numbers, and 7 and 8 belong second in each player's four: up and down are answered
// here, in the order shown (JoystickPreConfig::HandleEvent, 0x2402c0, gets messages 8 and 9 and may refuse the menu's own step).
static const u32 CONTROLLER_SCREEN = 0x8bd5060b;
static const int kControllerOrder[8] = {1, 7, 2, 3, 4, 8, 5, 6};
// (and as the wheels have them, top to bottom: Select Device, Calibration, Force Feedback, Advanced; see the wheels' screen below)
static const int kWheelOrder[8] = {7, 2, 3, 1, 8, 5, 6, 4};
static u32 device_text_hash(int player) { return pc_hash(player ? "CONTROLLER2_DEVICE" : "CONTROLLER1_DEVICE"); }
// the two arrows beside a player's choice (copies of the vibration row's LEFT_ARROW_n and RIGHT_ARROW_n)
static u32 device_arrow_hash(int player, int right)
{
    static const char *const kNames[2][2] = {{"LEFT_ARROW_D1", "RIGHT_ARROW_D1"}, {"LEFT_ARROW_D2", "RIGHT_ARROW_D2"}};
    return pc_hash(kNames[player & 1][right & 1]);
}

static void add_device_rows(u32 project)
{
    const u32 s = find_screen(project, CONTROLLER_SCREEN);
    if (!s || find_object(s, menuitem_hash(7), 1)) return;
    u32 item[9] = {}, mask[9] = {};
    float dy[9] = {}, was[9] = {}, row_y[9] = {};
    for (int n = 1; n <= 6; n++) {
        item[n] = find_object(s, menuitem_hash(n), 1);
        mask[n] = find_object(s, pc_hash(("MI_" + std::to_string(n) + "_MASK").c_str()), 2);
        if (!item[n] || !mask[n]) return;
        was[n] = fl(mask[n] + 52);
        dy[n] = fl(item[n] + 52) - was[n];
    }
    const u32 vib[2] = {find_object(s, 0x3fabc377, 1), find_object(s, 0xe2f33138, 1)};      // CONTROLLERn_VIBRATE_ONOFF
    const u32 arrows[2][2] = {{find_object(s, 0x7bcd6704, 2), find_object(s, 0x7c51b6d7, 2)},  // LEFT_ARROW_1, RIGHT_ARROW_1
                              {find_object(s, 0x7bcd6705, 2), find_object(s, 0x7c51b6d8, 2)}};
    std::vector<u32> bars;
    u32 label[2] = {};
    const u32 bar_hash = pc_hash("BOTTOM_MASK");
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
        if (LW(o + 8) == bar_hash && (s8)LB(o + 40) == 2) bars.push_back(o);
        if ((s8)LB(o + 40) == 1 && LW(o + 96) == 160205) label[0] = o;      // "Player 1"
        if ((s8)LB(o + 40) == 1 && LW(o + 96) == 160206) label[1] = o;      // "Player 2"
    }
    if (!vib[0] || !vib[1] || bars.empty()) return;
    const float kRow = 27.0f, kBar = 4.0f, kGap = 15.0f, kTop = 72.0f, kEnd = 341.0f;
    float y = kTop;
    for (int i = 0; i < 8; i++) {
        row_y[kControllerOrder[i]] = y;
        y += kRow + (i == 3 ? kGap : kBar);
    }
    for (int p = 0; p < 2; p++) {
        const int n = 7 + p, src = p ? 4 : 1;
        item[n] = clone_object(s, item[src], 32);
        SW(item[n] + 8, menuitem_hash(n));
        SW(item[n] + 96, 0);
        set_text(item[n], "Select Device");
        mask[n] = clone_object(s, mask[src]);
        SW(mask[n] + 8, pc_hash(("MI_" + std::to_string(n) + "_MASK").c_str()));
        dy[n] = dy[src];
    }
    for (int n = 1; n <= 8; n++) {
        set_fl(mask[n] + 52, row_y[n]);
        set_fl(item[n] + 52, row_y[n] + dy[n]);
        SB(mask[n] + 43, 5), SB(item[n] + 43, 5);
    }
    for (int p = 0; p < 2; p++) {
        const int row = p ? 6 : 3, mine = 7 + p;
        const float value_dy = fl(vib[p] + 52) - was[row];
        set_fl(vib[p] + 52, row_y[row] + value_dy);
        SB(vib[p] + 43, 5);
        for (u32 a : arrows[p])
            if (a) set_fl(a + 52, fl(a + 52) - was[row] + row_y[row]), SB(a + 43, 5);
        const u32 v = clone_object(s, vib[p], 40);
        SW(v + 8, device_text_hash(p));
        SW(v + 96, 0);
        set_fl(v + 52, row_y[mine] + value_dy);
        set_text(v, "None");
        for (int side = 0; side < 2; side++)
            if (const u32 a = arrows[p][side]) {
                const u32 mine_a = clone_object(s, a);
                SW(mine_a + 8, device_arrow_hash(p, side));
                set_fl(mine_a + 52, fl(a + 52) - row_y[row] + row_y[mine]);     // (the vibration's arrows are in their new row by now)
                SB(mine_a + 41, 0);                     // shown with its row highlighted (the handler below)
            }
        if (label[p]) {
            const int first = p ? 4 : 1;
            set_fl(label[p] + 52, fl(label[p] + 52) - was[first] + row_y[first]);
            SB(label[p] + 43, 5);
        }
    }
    // a bar under every row, down to the next row (the players' gap under the fourth, the panel's end under the last)
    std::sort(bars.begin(), bars.end(), [](u32 a, u32 b) { return fl(a + 52) < fl(b + 52); });
    while (bars.size() < 8) bars.push_back(clone_object(s, bars[0]));
    for (int i = 0; i < 8; i++) {
        const float top = row_y[kControllerOrder[i]] + kRow, bottom = i == 7 ? kEnd : row_y[kControllerOrder[i + 1]];
        set_fl(bars[(size_t)i] + 52, top);
        set_fl(bars[(size_t)i] + 60, (bottom - top) / 16.0f);      // the bar's texture is 16 high
        SB(bars[(size_t)i] + 43, 5);
    }
}

static u32 find_menu_screen(u32 hash);
// the menu of the screen that is up (FlailerScreenList, gp-21324: its node +412, the node's screens +8, a screen's menu +8)
static u32 menu_now()
{
    const u32 list = LW(gp() - 21324), node = list ? LW(list + 412) : 0, screens = node ? node + 8 : 0;
    const u32 screen = screens ? LW(screens) : 0;
    return screen && screen != screens ? LW(screen + 8) : 0;
}

// Each player's choice in its row: Automatic, None or the gamepad's name, with an arrow on each side while the row is highlighted
// (the user, 2026-11-23: "add arrows to the gamepad's choice too", pulsing as the game's are: alpha by a sine, 10 radians a
// second). A short word stands where the vibration's On / Off does, between arrows where its arrows are (446 and 583, the word
// centred on 524); a gamepad's name is longer than that room, so its right arrow goes to the panel's edge and the name and the
// left arrow as far left as the name is long.
//
// The places are set every tick and from the vibration row's objects, never as plain numbers: the screen's rows slide in from
// the right when it opens (OptionsScreenBase's slide moves an object with its group, and a copy keeps its original's group),
// and a place written while they slid was left behind by the rest of the slide: the choice ended up at the screen's left edge
// until it was changed (the user's picture, 2026-11-23). A copy is its original's distance from home away from its own.
//
// The choice is made in two steps (the user, 2026-11-23: "the choice is complete only when the player leaves the selector";
// taken at every step, a gamepad that chose None for its own player went to the other player at once and its held button went
// on choosing there). Select on the row opens the selector: its arrows start to pulse, Left and Right go through the choices,
// which are only shown; Select again takes what is shown, Back leaves it as it was. Up and Down do nothing meanwhile. With the
// selector closed the arrows stand still and Left and Right do nothing.
static bool g_wheel_screen;                 // the screen is up as the steering wheels' (pc_open_controller, below)
// A Controller screen object just made. Its address does not say so: the game makes the object anew every time the screen comes
// up, and the heap gives it the place of the one before, so "another address" was true the first time only. The wheels' rows
// were greyed once after the game's start and live again from the second visit on (the user, 2026-11-25: "on the inactive
// rows the selector must be inactive too"). The screen list's tick counts the frames in which another screen is up; a count
// that has moved since this screen's handler last ran means the screen went and came back.
static unsigned g_controller_away;
static bool g_rows_fresh, g_rows_look;      // the wheels' rows: their states to be told; the highlight to be looked at
static bool g_device_fresh;                 // the devices' names to be written again (the screens may have been loaded anew)
static u32 g_highlight_hidden[2];           // the highlight's two lines, hidden while no row of the wheels' screen is live
static bool wheel_row_live(int n);
static int g_wheel_back_row;                // the row of the wheels' screen a page or a screen was opened from: highlighted on the way back
static int g_calibration_watch;             // frames until speed.log is told what screen came after the wheels' Calibration was chosen
static int g_device_row;                    // the Select Device row that is highlighted: 7, 8, or 0
static int g_device_edit;                   // the row whose selector is open: 7, 8, or 0
static std::string g_device_shown;          // the choice shown in the open selector, not taken yet
static void controller_device_layout(u32 self, bool now)
{
    static u32 last_self;
    static std::string last[2];
    static int width[2];
    const u32 chunk = find_menu_screen(CONTROLLER_SCREEN);
    if (!chunk) return;
    const int alpha = 32 + (int)(96.0 * (1.0 + sin(menu_seconds() * 10.0)) * 0.5);
    for (int p = 0; p < 2; p++) {
        const u32 o = find_object(chunk, device_text_hash(p), 1);
        const u32 vib = find_object(chunk, p ? 0xe2f33138u : 0x3fabc377u, 1);
        if (!o || !vib) continue;
        // "Automatic", "None" (texts of the menus) or the gamepad's name: the choice made, or the one shown in the open selector
        std::string name = g_device_edit == 7 + p ? g_device_shown : g_wheel_screen ? pc_wheel_value(p) : window_pad_value(p);
        name = name.empty() ? "Automatic" : name == "none" ? "None" : name;
        if (name.size() > 26) name = name.substr(0, 25) + ".";
        if (now || g_device_fresh || self != last_self || name != last[p]) {
            last[p] = name;
            set_text(o, name);
            width[p] = (int)pc_call(fn::ObjectWidth, o);
            if (width[p] <= 0 || width[p] > 600) width[p] = (int)name.size() * 10;
        }
        const float w = (float)width[p];
        float centre = 524.0f, left = 446.0f, right = 583.0f;
        if (w > 105.0f) right = 616.0f, centre = 608.0f - w / 2, left = centre - w / 2 - 24.0f;
        const auto place = [](u32 obj, float x) {
            if (fl(obj + 48) != x) set_fl(obj + 48, x), SB(obj + 43, 5);
        };
        place(o, centre + fl(vib + 48) - 524.0f);
        for (int side = 0; side < 2; side++) {
            const u32 mine = find_object(chunk, device_arrow_hash(p, side), 2);
            const u32 src = find_object(chunk, (side ? 0x7c51b6d7u : 0x7bcd6704u) + (u32)p, 2);     // RIGHT_ARROW_n : LEFT_ARROW_n
            if (!mine || !src) continue;
            const bool show = g_device_row == 7 + p && !(g_wheel_screen && !wheel_row_live(7 + p));      // (none on a greyed row)
            if (((s8)LB(mine + 41) == 1) != show) pc_call(fn::SetVisibility, mine, show ? 1 : 0);
            if (!show) continue;
            place(mine, (side ? right : left) + fl(src + 48) - (side ? 583.0f : 446.0f));
            pc_call(fn::SetAlpha, mine, g_device_edit == 7 + p ? (u32)alpha : 128u);      // pulsing: the selector is open
        }
    }
    last_self = self;
    g_device_fresh = false;
}

// ---- the Controller screen as the steering wheels' ---------------------------------------------------------------------
// The user, 2026-11-24: "the wheels as an item of their own in the controls, with the same layout as the gamepads have now",
// and after the first build, a plain page of settings: "the wheel is still not made in the likeness of the gamepads". So the
// wheels' screen is the game's Controller screen itself, opened as the wheels' (Controls > Steering Wheel): the same two
// players' rows, with the wheels' words on them and the wheels' things behind them.
//      the gamepads'       the wheels'
//      Select Device       Select Device       whose wheel is whose (pcwheel.cpp: Automatic, None, a wheel by its name)
//      Calibration         Calibration         the game's own calibration screen of that player's port
//      Vibration           Force Feedback      On or Off, that player's wheel (hp2.ini's wheel_ffb1 / wheel_ffb2)
//      Configuration       Advanced            that player's wheel's own settings, the forces and the rotation ("PC Wheel 1" and
//                                              "PC Wheel 2", pcsettings.cpp). The wheels have one layout, so the row's place in
//                                              the game's handler is free; it stands last here (the user, 2026-11-25: "in the
//                                              row Advanced of each player, after the on / off switch")
// The words are put on the screen's own texts (the title, the rows' labels, the vibration's On / Off) while the screen is the
// wheels', and the game's are given back when it is the gamepads' again. A text set by its string loses its language id
// (FlailerTextChunk::SetString, 0x140e20, clears +96), so the id is kept here and set again (SetLanguageID, 0x140ea8). The game
// writes its own On / Off over the vibration's text when it likes: an id back on a text says so, and the word is put again.
static void wheel_words_off();
static void pad_words(bool on);
static void controller_rows_place(bool wheels);
void pc_open_controller(bool wheels)
{
    g_wheel_screen = wheels;
    g_wheel_back_row = 0;
    // (the words and the rows' places before the screen comes up: its first highlight is drawn where its row stands then)
    if (!wheels && !g_wheel_was.empty()) wheel_words_off();
    pad_words(!wheels);
    controller_rows_place(wheels);
    pc_open_page("Joystick PreConfig");
}
bool pc_controller_wheels() { return g_wheel_screen; }

// Where the rows stand. The wheels have no Configuration (one layout for all), and their three rows stand one place up, Select
// Device where the gamepads' Configuration is (the user, 2026-11-24: "raise the rows, so that Select Device is where
// Configuration was"); the Configuration row itself goes to the fourth place, as the wheels' Advanced. A row is its mask, its label and what
// it shows (the device's name and its arrows; On / Off and its arrows): all of them move by what the mask is away from its
// place, so this can be asked any number of times, and after the screens are loaded anew as well.
static float controller_row_y(int n)
{
    float y = 72.0f;                                    // add_device_rows: 27 a row, 4 between rows, 15 between the players
    for (int i = 0; i < 8; i++) {
        if (kControllerOrder[i] == n) return y;
        y += 27.0f + (i == 3 ? 15.0f : 4.0f);
    }
    return y;
}

static void controller_rows_place(bool wheels)
{
    const u32 chunk = find_menu_screen(CONTROLLER_SCREEN);
    if (!chunk) return;
    for (int p = 0; p < 2; p++) {
        const int rows[4] = {p ? 4 : 1, 7 + p, p ? 5 : 2, p ? 6 : 3};       // as the gamepads have them, top to bottom
        for (int i = 0; i < 4; i++) {
            const int n = rows[i], at = wheels ? rows[(i + 3) % 4] : n;
            const u32 mask = find_object(chunk, pc_hash(("MI_" + std::to_string(n) + "_MASK").c_str()), 2);
            if (!mask) continue;
            const float by = controller_row_y(at) - fl(mask + 52);
            if (by > -0.01f && by < 0.01f) continue;
            u32 group[5] = {mask, find_object(chunk, menuitem_hash(n), 1), 0, 0, 0};
            if (i == 1) {
                group[2] = find_object(chunk, device_text_hash(p), 1);
                group[3] = find_object(chunk, device_arrow_hash(p, 0), 2);
                group[4] = find_object(chunk, device_arrow_hash(p, 1), 2);
            } else if (i == 3) {
                group[2] = find_object(chunk, p ? 0xe2f33138u : 0x3fabc377u, 1);
                group[3] = find_object(chunk, 0x7bcd6704u + (u32)p, 2);         // LEFT_ARROW_n
                group[4] = find_object(chunk, 0x7c51b6d7u + (u32)p, 2);         // RIGHT_ARROW_n
            }
            for (u32 o : group)
                if (o) set_fl(o + 52, fl(o + 52) + by), SB(o + 43, 5);
        }
    }
}

// A player's rows as the wheels have them (the user, 2026-11-25: "in the wheel's settings every setting must be inactive
// where the game detects no wheel in the system"). A player's Calibration, Force Feedback and Advanced are live while that
// player has a wheel; Select Device, where a wheel is given to a player, while there is a wheel at all. With none connected
// every row is greyed, and what a greyed row shows (the device's name, On / Off) is dimmed with it, as the port's pages do.
// Told when the game sets the rows' states itself (its UpdateMenuItems), for a screen object just made, and when a wheel comes
// or goes: never frame after frame (the game takes the rows away as a screen goes).
static bool wheel_row_live(int n)
{
    if (n == 7 || n == 8) return pc_wheel_any();
    return n >= 1 && n <= 6 && pc_wheel_of(n >= 4 ? 1 : 0) >= 0;
}

static void wheel_rows_live(int player, u32 screen)
{
    for (int n : {player ? 4 : 1, player ? 5 : 2, player ? 6 : 3, 7 + player})
        pc_call(fn::GrayMenuItem, menuitem_hash(n), wheel_row_live(n) ? 1 : 0, screen);
    const u32 chunk = find_menu_screen(CONTROLLER_SCREEN);
    if (!chunk) return;
    if (const u32 o = find_object(chunk, device_text_hash(player), 1)) pc_call(fn::SetAlpha, o, wheel_row_live(7 + player) ? 128 : 40);
    if (const u32 o = find_object(chunk, player ? 0xe2f33138u : 0x3fabc377u, 1)) pc_call(fn::SetAlpha, o, wheel_row_live(player ? 6 : 3) ? 128 : 40);
}

// a word of the port's on a text of the screen, the text's own language id kept (was) for the day the game's word comes back
static void screen_word(std::map<u32, u32> &kept, u32 obj, const std::string &s)
{
    if (!obj) return;
    const u32 id = LW(obj + 96);
    const auto was = kept.find(obj);
    if (was == kept.end()) kept[obj] = id;
    else if (id) was->second = id;
    const auto shown = g_texts.find(obj);
    if (id || shown == g_texts.end() || shown->second != s) set_text(obj, s);
}

static void screen_words_off(std::map<u32, u32> &kept)
{
    for (const auto &w : kept) {
        g_texts.erase(w.first);
        if (w.second) pc_call(0x140ea8, w.first, w.second);
    }
    kept.clear();
}

static void wheel_word(u32 obj, const std::string &s) { screen_word(g_wheel_was, obj, s); }

static void wheel_words_off()
{
    screen_words_off(g_wheel_was);
    for (u32 &o : g_highlight_hidden) {     // (the highlight's lines, if the wheels' screen hid them)
        if (o) pc_call(fn::SetVisibility, o, 1);
        o = 0;
    }
    // (and what the wheels' greyed rows dimmed)
    if (const u32 chunk = find_menu_screen(CONTROLLER_SCREEN))
        for (int p = 0; p < 2; p++)
            for (u32 o : {find_object(chunk, device_text_hash(p), 1), find_object(chunk, p ? 0xe2f33138u : 0x3fabc377u, 1)})
                if (o) pc_call(fn::SetAlpha, o, 128);
}

// The gamepads' screen: a player's Calibration row, which is that player's page of the gamepad's settings here, is named for
// what it is (the user, 2026-11-25: "rename the gamepads' Calibration to Advanced as well", as the wheels' row of settings
// is). The wheels' Calibration is the game's calibration and keeps the game's word.
static void pad_words(bool on)
{
    if (!on) {
        if (!g_pad_was.empty()) screen_words_off(g_pad_was);
        return;
    }
    const u32 chunk = find_menu_screen(CONTROLLER_SCREEN);
    if (!chunk) return;
    for (int n : {2, 5}) screen_word(g_pad_was, find_object(chunk, menuitem_hash(n), 1), "Advanced");
}

// the screen's title: the text that says "Controller" (the language's 100002 or 100003), found once for a screen's data
static u32 controller_title(u32 chunk)
{
    static u32 of, title;
    if (of != chunk || (title && !g_wheel_was.count(title) && LW(title + 96) != 100002 && LW(title + 96) != 100003)) {
        of = chunk, title = 0;
        for (u32 o = LW(chunk + 32); o && o != chunk + 32; o = LW(o))
            if ((s8)LB(o + 40) == 1 && (LW(o + 96) == 100002 || LW(o + 96) == 100003)) title = o;
    }
    return title;
}

static void wheel_rows(u32 self, bool tick)
{
    const u32 chunk = find_menu_screen(CONTROLLER_SCREEN);
    if (!chunk) return;
    wheel_word(controller_title(chunk), "Wheel");           // (one word: "Steering Wheel" did not fit the title, and "Steering" was left of it)
    for (int p = 0; p < 2; p++) {
        wheel_word(find_object(chunk, menuitem_hash(p ? 4 : 1), 1), "Advanced");
        wheel_word(find_object(chunk, menuitem_hash(p ? 6 : 3), 1), "Force Feedback");
        wheel_word(find_object(chunk, p ? 0xe2f33138u : 0x3fabc377u, 1), g_cfg.wheel_ffb[p] ? "On" : "Off");
    }
    // A screen object just made, or a wheel come or gone: the rows' states, and the highlight. The menu starts on its first row
    // by number, which is the wheels' last (Advanced): the highlight goes to the row the player came back to (a page or the
    // calibration was opened from it), else to player 1's Select Device, the first row shown; and off a row that is greyed, to
    // the first one that is not (with no wheel there is none, and it stays).
    static int last_state = -1;
    static bool placed;
    const int state = (pc_wheel_any() ? 1 : 0) | (pc_wheel_of(0) >= 0 ? 2 : 0) | (pc_wheel_of(1) >= 0 ? 4 : 0);
    if (g_rows_fresh || state != last_state) {
        if (g_rows_fresh) placed = false;
        g_rows_fresh = false;
        last_state = state;
        g_rows_look = true;
        for (int p = 0; p < 2; p++) wheel_rows_live(p, LW(self + 100));
    }
    // What a greyed row shows stays dim: the game sets the On / Off's colour itself, and the rows' slide in sets their alpha.
    // (A text's alpha is the top byte of its colour, +92: FlailerTextChunk's SetAlpha, 0x140ed0.)
    for (int p = 0; p < 2; p++) {
        const u32 shown[2] = {find_object(chunk, device_text_hash(p), 1), find_object(chunk, p ? 0xe2f33138u : 0x3fabc377u, 1)};
        const bool live[2] = {wheel_row_live(7 + p), wheel_row_live(p ? 6 : 3)};
        for (int k = 0; k < 2; k++)
            if (shown[k] && !live[k] && (LW(shown[k] + 92) >> 24) > 40) pc_call(fn::SetAlpha, shown[k], 40);
    }
    // With no row live there is nothing to highlight (the user, 2026-11-25, of the frame on a greyed Select Device: "this
    // highlight must not be there either"). The highlight is OptionsScreenBase::HandleHighlight's (0x1f4e68): two lines, over
    // and under the row (0xc671680c and 0x32c91dae, moved to the row's mask), and the row's mask as the current one of the
    // screen's selection set (this +4; SelectionSet::SetCurrentItem, 0x16e270: the current object +132 is hidden and the others
    // shown where its +144 is set, the other way round where not). Both are undone here and put back when a row comes alive.
    {
        const u32 set = LW(self + 4), current = set ? LW(set + 132) : 0;
        const bool current_hidden = set && LW(set + 144) != 0;
        if (!pc_wheel_any()) {
            const u32 own = find_menu_screen(LW(self));
            const u32 lines[2] = {own ? find_object(own, 0xc671680cu) : 0, own ? find_object(own, 0x32c91daeu) : 0};
            for (int k = 0; k < 2; k++)
                if (lines[k] && (s8)LB(lines[k] + 41) == 1) {
                    pc_call(fn::SetVisibility, lines[k], 0);
                    g_highlight_hidden[k] = lines[k];
                }
            if (current && ((s8)LB(current + 41) == 1) != current_hidden) pc_call(fn::SetVisibility, current, current_hidden ? 1 : 0);
        } else if (g_highlight_hidden[0] || g_highlight_hidden[1]) {
            for (u32 &o : g_highlight_hidden) {
                if (o) pc_call(fn::SetVisibility, o, 1);
                o = 0;
            }
            if (current) pc_call(fn::SetVisibility, current, current_hidden ? 0 : 1);
        }
    }
    // a greyed Force Feedback row shows no arrows either (the game shows the vibration's two with the row highlighted)
    for (int p = 0; p < 2; p++) {
        if (wheel_row_live(p ? 6 : 3)) continue;
        for (u32 h : {0x7bcd6704u + (u32)p, 0x7c51b6d7u + (u32)p})         // LEFT_ARROW_n, RIGHT_ARROW_n
            if (const u32 a = find_object(chunk, h, 2))
                if ((s8)LB(a + 41) == 1) pc_call(fn::SetVisibility, a, 0);
    }
    if (!tick || !g_rows_look) return;
    const u32 menu = menu_now();
    if (!menu) return;
    g_rows_look = false;
    const u32 active = LW(menu + 8);
    int on = 0;
    for (int n = 1; active && n <= 8; n++)
        if (LW(active + 12) == menuitem_hash(n)) on = n;
    int want = on;
    if (!placed) {
        placed = true;
        want = g_wheel_back_row ? g_wheel_back_row : 7;
        g_wheel_back_row = 0;
    }
    if (!want || !wheel_row_live(want)) {
        want = 0;
        for (int n : kWheelOrder)
            if (!want && wheel_row_live(n)) want = n;
    }
    if (want && want != on) pc_call(0x16a3a8, menu, menuitem_hash(want));           // FlailerMenu::SetActiveMenuItem
}

// JoystickPreConfig::HandleEvent (0x2402c0: this, message, ScreenCallbackData: +0 the row's hash, +4 the port, +8 Param, +12 the
// sound). The two Select Device rows are the port's (the selector above: window_pad_step through Automatic, None and each
// gamepad plugged in; window_pad_set takes one, never the one the other player has by name: the two change places). They
// answer either pad and the keys, as a player with no gamepad must be able to choose one. Up and Down are answered for every
// row, in the order shown.
void HOOK_JoystickPreConfigHandleEvent(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0], msg = c.r[5].w[0], data = c.r[6].w[0];
    const int row = data ? (int)(LW(data) - menuitem_hash(1)) + 1 : 0;      // MENUITEM_n's n
    if (!g_wheel_screen && !g_wheel_was.empty()) wheel_words_off();         // the gamepads' again: the game's own words
    if (g_wheel_screen) pad_words(false);
    bool fresh = false;
    {   // a screen object just made (g_controller_away)
        static unsigned seen;
        static u32 last_self;
        fresh = seen != g_controller_away || self != last_self;
        seen = g_controller_away;
        last_self = self;
    }
    if (fresh) {
        // its rows where this mode has them (the screens may have been loaded anew since it was opened), and their states
        controller_rows_place(g_wheel_screen);
        g_rows_fresh = true;
        g_device_fresh = true;
    }
    // another screen object, or the highlight on another row (the pointer put it there): an open selector is left as it was; and
    // one whose row went grey under it (the wheel went) is closed
    if (fresh || (msg == 4 && row != g_device_edit)) g_device_edit = 0;
    if (g_wheel_screen && g_device_edit && !wheel_row_live(g_device_edit)) g_device_edit = 0;
    if (g_device_edit) {
        // the selector is open: Left and Right show the next choice, Select takes it, Back gives it up; nothing else is heard
        const int player = g_device_edit - 7;
        if (msg == 6 || msg == 7) {
            g_device_shown = g_wheel_screen ? pc_wheel_step(g_device_shown, msg == 6 ? -1 : 1) : window_pad_step(g_device_shown, msg == 6 ? -1 : 1);
            SW(data + 12, msg == 6 ? 1 : 2);
        } else if (msg == 1) {
            if (g_wheel_screen) pc_wheel_set(player, g_device_shown);
            else window_pad_set(player, g_device_shown);
            pc_config_save();
            g_device_edit = 0;
        } else if (msg == 17) {
            SW(data + 8, 0);                            // Back is the selector's: the screen stays
            g_device_edit = 0;
        } else if (msg == 8 || msg == 9) {
            SW(data + 8, 1);                            // no step to another row
            SW(data + 12, 0);
        } else if (msg == 18 || msg == 4) {
            orig(c);
        }
        if (msg != 18) controller_device_layout(self, true);
        else controller_device_layout(self, false);
        if (g_wheel_screen) wheel_rows(self, msg == 18);
        return;
    }
    if (g_wheel_screen && (row == 7 || row == 8) && (msg == 1 || msg == 6 || msg == 7) && !wheel_row_live(row)) {
        // (no wheel connected: there is nothing to choose from, and the row is greyed)
        blurb_text(self + 224, row == 8 ? "Player 2 has no steering wheel." : "Player 1 has no steering wheel.");
        pc_call(fn::BlurbAnimate, self + 224);
        SW(data + 12, 0);
        return;
    }
    if (msg == 1 && (row == 7 || row == 8)) {
        g_device_edit = row;
        g_device_shown = g_wheel_screen ? pc_wheel_value(row - 7) : window_pad_value(row - 7);
        controller_device_layout(self, true);
        return;
    }
    if ((msg == 6 || msg == 7) && (row == 7 || row == 8)) {
        SW(data + 12, 0);                               // the selector is closed: Select opens it
        return;
    }
    if ((msg == 8 || msg == 9) && row >= 1 && row <= 8) {
        const u32 menu = menu_now();
        const int *const order = g_wheel_screen ? kWheelOrder : kControllerOrder;
        // (the menu's own step is refused whatever comes of this one: it goes by the rows' numbers, and with every row of the
        // wheels' screen greyed it was the menu's step that still moved the highlight)
        SW(data + 8, 1);
        bool stepped = false;
        int at = 0;
        for (int i = 0; i < 8; i++)
            if (order[i] == row) at = i;
        for (int k = 1; menu && k < 8; k++) {
            const int next = order[(at + (msg == 9 ? k : 8 - k)) % 8];
            bool usable = false;
            for (u32 item = LW(menu); item && item != menu; item = LW(item))
                if (LW(item + 12) == menuitem_hash(next)) usable = (LW(item + 8) & 1) != 0;
            if (!usable || (g_wheel_screen && !wheel_row_live(next))) continue;       // greyed: stepped over, as the menu does
            pc_call(0x16a3a8, menu, menuitem_hash(next));       // FlailerMenu::SetActiveMenuItem
            pc_call(0x16e038, msg == 9 ? 4 : 3);        // MakeFrontendSound: up / down
            stepped = true;
            break;
        }
        if (!stepped) SW(data + 12, 0);                 // nowhere to go: no sound of a step either
        return;
    }
    // The screen as the wheels' (above): a player's Advanced, Calibration and Force Feedback.
    if (g_wheel_screen && row >= 1 && row <= 6 && (msg == 1 || msg == 6 || msg == 7)) {
        const int player = row >= 4 ? 1 : 0, kind = (row - 1) % 3;      // 0 Advanced, 1 Calibration, 2 Force Feedback
        if (pc_wheel_of(player) < 0) {
            // (the rows of a player with no wheel are greyed; if one is pressed all the same, it says why nothing comes of it)
            blurb_text(self + 224, player ? "Player 2 has no steering wheel." : "Player 1 has no steering wheel.");
            pc_call(fn::BlurbAnimate, self + 224);
            SW(data + 12, 0);
        } else if (kind == 0) {
            if (msg == 1) {
                g_wheel_back_row = row;
                pc_open_page(player ? "PC Wheel 2" : "PC Wheel 1");
            } else {
                SW(data + 12, 0);
            }
        } else if (kind == 1) {
            if (msg == 1) {
                // The game's own way to its calibration screen: its handler's Select of this row (0x240564) changes the screen
                // from inside itself, for the row's own player, who is put in as the one who pressed. (Four builds opened the
                // screen from here with the port's own call of the same ChangeToScreen, and nothing came up: the user,
                // 2026-11-24, "still does not open". Why that call does not do what the game's does is not known; the game's
                // own did open the screen in the build of 19:52. speed.log has what the port's device was, and what screen
                // was up half a second later.)
                const u32 type = pc_call(0x154308, (u32)player);
                fprintf(stderr, "menus: the wheels' Calibration, player %d: wheel %d, the port's device type %u, plugged in %u, can be calibrated %u\n",
                        player + 1, pc_wheel_of(player), type, pc_call(0x1542f0, (u32)player), pc_call(0x11d430, type));
                const u32 pressed_by = LW(data + 4);
                SW(data + 4, (u32)player);
                g_wheel_back_row = row;
                orig(c);
                SW(data + 4, pressed_by);
                g_calibration_watch = 30;
            } else {
                SW(data + 12, 0);
            }
        } else {
            g_cfg.wheel_ffb[player] ^= 1;
            pc_config_save();
            if (msg != 1) SW(data + 12, msg == 6 ? 1 : 2);
            wheel_rows(self, false);
        }
        return;
    }
    // Calibration (rows 2 and 5: the game's MakeCalibrationScreenAvailable names MENUITEM_2 and _5) with a device the game has
    // nothing to calibrate in, a gamepad: that player's own page of the gamepad's settings (the user, 2026-11-24; pcsettings.cpp,
    // "PC Pad 1" and "PC Pad 2"). A wheel, which the game does calibrate, goes the game's way.
    // (Whatever the port's device is at the moment: this is the gamepads' screen, and a wheel's calibration is on the wheel's
    // own page. The first build asked the game whether the device can be calibrated, and with a wheel there the row went on
    // opening the wheel's screen: the user, 2026-11-24, "Calibration still has the wheel".)
    const bool pad_setup_row = row == 2 || row == 5;
    if (msg == 1 && pad_setup_row) {
        pc_open_page(row == 5 ? "PC Pad 2" : "PC Pad 1");
        return;
    }
    // A player's rows answer that player's own device in the game: the handler compares the port the press came from (the
    // callback data's +4) with the row's player, and drops another's. With one keyboard or one gamepad nobody could open player
    // 2's layouts or switch their vibration (the user, 2026-11-24: "player 2's layouts do not open"). Here a row is its
    // player's whoever pressed; the layouts' own screen is made to listen the same way (HOOK_JoystickConfigHandleScreenCallback).
    const bool own_row = data && row >= 1 && row <= 6 && (msg == 1 || msg == 6 || msg == 7);
    const u32 pressed_by = own_row ? LW(data + 4) : 0;
    if (own_row) SW(data + 4, row >= 4 ? 1 : 0);
    orig(c);
    if (own_row) SW(data + 4, pressed_by);
    if (msg == 4 && pad_setup_row && !g_wheel_screen) {
        blurb_text(self + 224, row == 5 ? "The dead zones, the steering and the vibration of player 2's gamepad."
                                        : "The dead zones, the steering and the vibration of player 1's gamepad.");
        pc_call(fn::BlurbAnimate, self + 224);
    }
    // The frame of the highlighted row (the lines over and under it, the row's mask in the selection set) is the base screen's,
    // OptionsScreenBase::HandleHighlight (0x1f4e68: this, message, data, the row's mask), called before this handler with no
    // mask: it then finds the mask by the row, and knows MENUITEM_1..7 only. For the eighth it took no object at all and put
    // the lines at the top of the screen (the user's picture, 2026-11-23: a yellow line up there with player 2's Select Device
    // chosen). So it is called again here for that row, with its mask named.
    if (msg == 4 && row == 8) pc_call(0x1f4e68, self, 4, data, pc_hash("MI_8_MASK"));
    if (msg == 4 && (row == 7 || row == 8) && !g_wheel_screen) {
        blurb_text(self + 224, row == 7 ? "Select, then choose the gamepad of player 1." : "Select, then choose the gamepad of player 2.");
        pc_call(fn::BlurbAnimate, self + 224);
    }
    if (msg == 4 && g_wheel_screen && row >= 1 && row <= 8) {
        // the wheels' screen: what each row is
        const char *text = !wheel_row_live(row) ? (row == 8 || (row >= 4 && row <= 6) ? "Player 2 has no steering wheel." : "Player 1 has no steering wheel.")
                         : row == 7 ? "Select, then choose the steering wheel of player 1."
                         : row == 8 ? "Select, then choose the steering wheel of player 2."
                         : row % 3 == 1 ? "The forces and the rotation of this player's wheel."
                         : row % 3 == 2 ? "The game's own calibration of the wheel and its pedals."
                         : "Force feedback of this player's wheel, on or off.";
        blurb_text(self + 224, text);
        pc_call(fn::BlurbAnimate, self + 224);
    }
    if (msg == 4) g_device_row = row == 7 || row == 8 ? row : 0;
    if (msg == 18 || msg == 4) controller_device_layout(self, false);
    if (g_wheel_screen && msg == 4 && row >= 1 && row <= 8 && !wheel_row_live(row)) g_rows_look = true;     // (off a greyed row)
    if (g_wheel_screen) wheel_rows(self, msg == 18);
    else if (msg == 18 || msg == 4) pad_words(true);
}

// JoystickPreConfig::UpdateMenuItems (0x240870: this, the port, a bool): the rows a player's device allows. The game opens
// Calibration to what it can calibrate (a wheel: CanJoystickBeCalibrated) and greys it for a gamepad. Here the row is every
// device's: a gamepad's is the port's page of that player's settings (HOOK_JoystickPreConfigHandleEvent, rows 2 and 5).
void HOOK_JoystickPreConfigUpdateMenuItems(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0], port = c.r[5].w[0];
    orig(c);
    pc_call(0x240988, self, port, 1);       // MakeCalibrationScreenAvailable(this, port, true)
    if (g_wheel_screen && port < 2) wheel_rows_live((int)port, LW(self + 100));        // the screen as the wheels': its own rows
}

// The layouts' list is the pad type's, ten at most, and the same for both players: the eight of the game's, the modern one
// and player 1's own (ps2.cpp). A player's screen must have that player's own as the tenth, so while a function of the
// layouts' screen runs (JoystickConfigScreen +0 is its port) the list read for the DualShock 2 (GetJoystickConfigs,
// 0x155040: the buffer, its room, the pad's type; the count back) has player 2's number in that place for player 2's screen.
// Until 2026-11-25 the list had both players' and each screen stepped over the other's; with the modern layout there are
// eleven, and the list has ten places. A layout's letter is its place in this list, so the modern one is I and a player's
// own J, for both players (the user, the same day: "let the Custom layout be J").
static int g_config_port = -1;
struct ConfigPort {
    int before;
    explicit ConfigPort(u32 screen) : before(g_config_port) { g_config_port = screen ? (int)(LW(screen) & 1) : -1; }
    ~ConfigPort() { g_config_port = before; }
};

void HOOK_GetJoystickConfigs(Ctx &c, void (*orig)(Ctx &))
{
    const u32 list = c.r[4].w[0], type = c.r[6].w[0];
    orig(c);
    if (type != 0x79 || g_config_port != 1) return;
    const u32 n = c.r[2].w[0];
    for (u32 i = 0; i < n && i < 10; i++)
        if (LW(list + i * 4) == PC_CUSTOM_LAYOUT) SW(list + i * 4, PC_CUSTOM_LAYOUT + 1);
}

// ChooseJoystickConfigurationNumber (0x1550d0: the pad's type, the layout wanted): the layout if the type's list has it, else
// the list's first. Player 2's own is not in the list as it is kept, and is a DualShock 2's layout all the same.
void HOOK_ChooseJoystickConfig(Ctx &c, void (*orig)(Ctx &))
{
    if (c.r[4].w[0] == 0x79 && c.r[5].w[0] == PC_CUSTOM_LAYOUT + 1) {
        c.r[2].d[0] = PC_CUSTOM_LAYOUT + 1;
        return;
    }
    orig(c);
}

// JoystickConfigScreen::InitCurrentDisplayedConfig (0x23e0b0: this): the layout the screen shows first, the port's if the list
// has it. From the screen's constructor too, where no other hook of the screen is around it.
void HOOK_InitCurrentDisplayedConfig(Ctx &c, void (*orig)(Ctx &))
{
    const ConfigPort whose(c.r[4].w[0]);
    orig(c);
}

// JoystickConfigScreen::HandleScreenCallback (0x23e148: this, message, ScreenCallbackData): a player's layouts, A to D. The game
// hears the screen's own player alone there (+0 is the screen's port; Back from another port is dropped), so a screen opened by
// the other player's device could not even be left. Every device is the screen's player here.
void HOOK_JoystickConfigHandleScreenCallback(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], data = c.r[6].w[0];
    const bool mine = self && data;
    const ConfigPort whose(self);
    // Select (message 1) is "take this layout and go back" there, for the player's own layout as for any other. The page
    // where its buttons are chosen (pcsettings.cpp, "PC Layout 1" and "PC Layout 2") opens by Delete, or Square / X on a
    // gamepad (the user, 2026-11-25: "let Enter / Cross / A confirm the choice, and Square / X / Del open the editing"; until
    // then Select opened the page and the layout could only be taken by Back). Asked at every tick of the screen (message
    // 18), so that a press is one press; the layout shown is the port's already (CycleConfiguration sets it at each step).
    // The pointer's click on the hint under the list is the same press (mouse_frame).
    bool edit = false;
    if (self && c.r[5].w[0] == 18) {
        edit = window_delete_pressed();
        edit = g_mouse_edit || edit;
        g_mouse_edit = false;
        // With the help up only its own button reaches the screen (issue 77: Square on layout J opened the editing page under
        // the help); the press is read above, so it does not fire once the help is gone.
        g_pc_ctx = &c;
        if (pc_help_up()) edit = false;
    }
    if (edit && pc_custom_layout(LW(self + 4))) {
        g_pc_ctx = &c;
        pc_open_page(LW(self) & 1 ? "PC Layout 2" : "PC Layout 1");
        return;
    }
    const u32 pressed_by = mine ? LW(data + 4) : 0;
    const bool tick = self && c.r[5].w[0] == 18;
    if (mine) SW(data + 4, LW(self));
    orig(c);
    if (mine) SW(data + 4, pressed_by);
    // (the screen sets its help at every tick, SetHelpOverride, 0x16d448, with nothing for "the screen's own list": after it)
    if (tick && pc_custom_layout(LW(self + 4))) {
        static u32 lines;
        g_pc_ctx = &c;
        if (!lines) lines = pc_keep(16), SW(lines, 801601), SW(lines + 4, (u32)kHelpEdit), SW(lines + 8, 801602);
        pc_call(0x16d448, lines);
    }
}

// FlailerScreenList::JoyHandler (0x16cab0: the port, the event, pressed, the list): every button of the menus comes through here.
// A screen made for one player hears that player's port alone (FlailerScreen's port, +16: FlailerScreen::JoyHandler, 0x16aa00,
// and IsPortFiltered, 0x16b3b0, drop the others), and a player's layouts ("Joystick Config Port2") and calibration are such
// screens: opened from player 1's device or the keyboard, they heard nothing of it, not even Back (the user, 2026-11-24:
// "player 2's layouts open, but I cannot leave the menu"). So while one of those screens is up, a button of any port is the
// screen's own player's. (The first try gave the screen itself to every port, SetScreenFilterPort with -1. But that port is
// also whose screen it is: FlailerScreen::Activate hands it to the screen's callback, which made the layouts of "player -1",
// and both players' screens said "No configs available": the user's picture of the same day.)
static int g_press_port;                 // the port of the menus' last press

// The port of the front screen of a list of menus (FlailerScreen +16): the one player it is for, -1 (~0u) anybody
static u32 screen_port(u32 list)
{
    const u32 node = list ? LW(list + 412) : 0, screens = node ? node + 8 : 0, screen = screens ? LW(screens) : 0;
    return screen && screen != screens ? LW(screen + 16) : ~0u;
}
// The race is paused, and the menu up is player 2's: it was they who paused
static bool pause_of_player2()
{
    if (!pc_racing()) return false;
    const u32 rc = LW(gp() - 22216);
    return rc && LW(rc) == 6 && screen_port(LW(gp() - 21324)) == 1;
}
void HOOK_JoyHandler__17FlailerScreenList12JoystickPort8JoyEventUcPv(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    if (c.r[6].w[0] & 0xff) g_press_port = (int)(c.r[4].w[0] & 1);     // (whose press opened the help: pc_help_player)
    const std::string name = screen_name();
    if (name.rfind("Joystick Config Port", 0) == 0 || name.rfind("Joystick Calibration Port", 0) == 0)
        c.r[4].d[0] = name.back() == '2' ? 1 : 0;
    // The pause menu is the player's who paused, and hears that port alone. With player 2 on the keyboard the pause can be theirs
    // (player 1 has finished, player 2 drives on: Esc is player 2's then), and in a menu the whole keyboard and the mouse are
    // player 1's port: nothing in that menu could be chosen, nor could it be left. There they are player 2's.
    // (The mouse is that player's in any case: pc_mouse_buttons.)
    const u32 whose = screen_port(c.r[7].w[0]);
    if (whose == 1 && !(c.r[4].w[0] & 1) && pause_of_player2() && window_input_kind() != 1 && window_player2_keys()) c.r[4].d[0] = 1;
    // (the port's own rows go by the same rule as the game's: another player's buttons are not this menu's)
    if (whose == ~0u || whose == c.r[4].w[0]) {
#ifdef HP2_DEBUGCAM
        if (photo_menu_event(c)) return;
#endif
        if (fov_menu_event(c)) return;
    }
    // Select (Cross, Start) on Challenge's Start Race: Players' to the game (menu_select); on a row with a value, Setup's too: Right. (Not while a
    // question is up: the press is its answer.)
    const u32 event = c.r[5].w[0], start = event == 7 || event == 9 ? start_row_item(menu_now()) : 0;
    if ((event == 7 || event == 9) && !start && !pc_popup_up() && start_screen_value(menu_now())) c.r[5].d[0] = 6;
    if (start) SW(start + 12, menuitem_hash(1));
    orig(c);
    if (start) SW(start + 12, start_row_hash());
}

// The highlight's flare (tHighlightAnimation, 0x248870: on a row's highlight a copy of the row's text swells and fades over it) is
// a text object of each screen, 0xab671c9a. Animate (0x248970) copies the row into it with CopyFlailerText (0x1410a0), which takes
// the object's 64 bytes from +40: the font, the format, the colour, the LanguageID and only the first four bytes of the string.
// The game's rows have a LanguageID, and the copy shows the row's word. A text the port writes has none (SetString clears it), so
// the copy was its first four letters and then what the flare object had before: a word of another length, swelling round the
// wrong middle (the user, 2026-11-26: "the highlight's animation does not match the row's name, on every screen"). The string is
// now copied whole (HOOK_CopyFlailerText), and here the flare object of every screen gets room for it: Options' had 5 letters.
// A copy with 40, appended to the screen; the old one loses its name, so the game finds the new one (FindFlailerObject by name).
static const u32 kHighlightText = 0xab671c9a;
static void roomy_highlight_texts(u32 project)
{
    u32 sl = project + 12;
    for (u32 s = LW(sl); s && s != sl; s = LW(s)) {
        const u32 o = find_object(s, kHighlightText, 1);
        if (!o || LW(o + 84) >= 40) continue;
        clone_object(s, o, 40);
        SW(o + 8, 0);
    }
}

// CopyFlailerText (0x1410a0: to, from), the flare's copy above. A text with no LanguageID shows its own string: that is copied
// whole, as far as `to` has room (its MaxChars before the copy, which the copy overwrites with `from`'s). A text with a
// LanguageID is the game's copy as it was, and `to` keeps its own MaxChars after every copy: Render reads MaxChars only for a text's
// own string (its end, +100 + MaxChars; a LanguageID's text goes by its length), and GetScaledWidth not at all. Kept only after
// the copies of our own texts, a game's row in between left the flare with that row's MaxChars, and the next copy of ours went as
// far as that: the pause's Photo Mode lit in part after Options and whole after Quit Race, past the flare's room (the user,
// 2026-12-02: "after Options not every letter of Photo Mode lights up; coming from Quit, all of them").
void HOOK_CopyFlailerText(Ctx &c, void (*orig)(Ctx &))
{
    const u32 to = c.r[4].w[0], from = c.r[5].w[0];
    const u32 room = to ? LW(to + 84) : 0;
    orig(c);
    if (to) SW(to + 84, room);
    if (!to || !from || LW(from + 96) != 0 || room < 2) return;
    const u32 from_room = LW(from + 84);
    u32 n = 0;
    while (n + 1 < room && n < from_room && LB(from + 100 + n)) {
        SB(to + 100 + n, LB(from + 100 + n));
        n++;
    }
    SB(to + 100 + n, 0);
    SW(to + 84, room);
}

// The car select screen on a wide picture (the pilot of wide menus, native.cpp g_carsel_now; the user, 2026-11-27: "to the
// edges"): the hints at the bottom left (Help, Back) by the left edge; the colours' column by the right edge; everything else
// (the car's name, the cars' strip and its arrows, the specs, the counts, the locked panel) in the middle, all of it
// together. The sheets across the whole screen and the grid are not these (unstretch_2d).
// The same for the two players' car select (SELECT_CAR_2P, 0x18dc8e52: a half of the screen each, one above the other, each with its
// showroom, strip, specs and colours; the lower half is 0x18dc8e53, player 2's): the user, 2026-11-27, "as on
// one player".
static void carsel_parts(u32 project)
{
    // (the car's name, CAR_LOGO, was by the left edge till the user's picture of 2026-11-27: "let the cars' names stay as on 4:3";
    // its picture is 832 texels across, the name, a red line and the NFS mark: in the middle with the rest now)
    const u32 right[] = {pc_hash("SWATCH_FRAME"), pc_hash("UP_ARROW"), pc_hash("DOWN_ARROW")};
    int counts[3] = {};
    for (u32 hash : {0xb5074ab4u, 0x18dc8e52u, 0x18dc8e53u}) {
    const u32 s = find_screen(project, hash);
    if (!s) continue;
    for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
        const u32 name = LW(o + 8);
        const std::string nm = pc_str(o + 16);
        float k = 0.5f;
        for (u32 h : right) k = name == h ? 1.0f : k;
        if (nm.rfind("SWATCH_", 0) == 0) k = 1.0f;
        if (fl(o + 48) < 200.0f && fl(o + 52) > 400.0f && fl(o + 52) < 480.0f) k = 0.0f;      // the hints at the bottom left
        // The two players' car select, his "variant 2" (2026-11-27, on his picture: "move the text, the selector and the cars
        // more organically"): each half's specs and car name (with its class and line) by the left edge; the cars in the middle
        // (native.cpp, NativeFrame::view_shift). The halves are two screens: 0x18dc8e52 the upper (player 1), 0x18dc8e53 the lower
        // (player 2: FADEOVERLAYP2, y 240..480). The strip of cars stays in the middle as 4:3 has it (his next picture: "leave
        // player 1's selector where player 2's is now", that is, in the middle; it had gone to the right edge).
        if (hash == 0x18dc8e52u || hash == 0x18dc8e53u)
            if (nm.rfind("SPEC", 0) == 0 || nm == "CAR_LOGO" || nm == "CAR_LOGO_NFS" || nm == "CLASS" || nm == "CLASS_NAME" || nm == "ORANGELINE")
                k = 0.0f;
        native_menu_part(o, k);
        counts[k == 0.0f ? 0 : k == 1.0f ? 2 : 1]++;
    }
    }
    fprintf(stderr, "menus: the car select screens on a wide picture: %d objects by the left edge, %d in the middle, %d by the right\n", counts[0],
            counts[1], counts[2]);
    // Its windows (the transmission's choice, SELECT_CAR_DIALOG, and the two of the same look, 0x6344da01 and 02: the handling's):
    // their bands (the title's bar, the red line, the sheet of the choices, the white line under it, at 86 of 640) part 2, as the
    // game has them (the same fractions of the wide screen as of 4:3); the title (POPUP_LINE_1) part 3 and the choices (POPUP_1..3)
    // part 4: their left ends at the game's fraction, their letters at the 4:3 size; the flash part 5, by its row (native.cpp,
    // unstretch_2d; the user's pictures, 2026-11-27). Not the dark sheet over the whole screen (at 0 or
    // -1: across as it is), nor a band the window keeps off the screen (876..).
    int bands = 0, texts = 0;
    const u32 title = pc_hash("POPUP_LINE_1"), choices[] = {pc_hash("POPUP_1"), pc_hash("POPUP_2"), pc_hash("POPUP_3")};
    for (u32 hash : {0x41c2fdc3u, 0x6344da01u, 0x6344da02u})
        if (const u32 d = find_screen(project, hash))
            for (u32 ol = d + 32, o = LW(ol); o && o != ol; o = LW(o)) {
                const u32 name = LW(o + 8);
                if ((s8)LB(o + 40) != 1) {
                    if (fl(o + 48) > 50.0f && fl(o + 48) < 100.0f) native_menu_part(o, 2.0f), bands++;
                } else if (name == title) {
                    native_menu_part(o, 3.0f), texts++;
                } else if (name == choices[0] || name == choices[1] || name == choices[2]) {
                    native_menu_part(o, 4.0f), texts++;
                } else if (name == kHighlightText) {
                    // the selection's flash, the copy of the chosen row the game blows up from its middle (roomy_highlight_texts'
                    // copy by now): placed by its row (the user, 2026-11-27: "now the selection's animation slid off")
                    native_menu_part(o, 5.0f), texts++;
                }
            }
    fprintf(stderr, "menus: the car select's windows: %d bands as 4:3 has them, %d texts in them\n", bands, texts);
}

// The wide menus (native.cpp, g_wide_menu_now): the main menu first (2026-11-27), then every screen with its background (the user,
// the same day: "can you make all the other screens the same?", by groups: first these). The screens of FRONTB with the main
// menu's background, the grid, the blueprints, the fade, the top bar (and most the video panel): the modes, Challenge and its
// event tree, Race Setup, Options and its screens, the gamepad's, the profiles', the jukebox, the credits. And the port's own pages
// (copies of Options' screens).
static const u32 kWideMenus[] = {
    MAIN_MENU_SCREEN, 0x5b35f533 /* COPS_ON_MODE_SELECT */, 0x033e7771 /* COPS_OFF_MODE_SELECT */, 0xe55f1297 /* CHALLENGE_BE_A_COP */,
    0x2d62cfe2 /* CHALLENGE */, 0xd1eadbca /* RACE_SETUP */, 0xb6657464 /* JOYSTICK_CONFIG */, OPTIONS_SCREEN, 0x28891a22 /* CUSTOMIZE_HUD */,
    DISPLAY_SCREEN, 0xa4031ef6 /* JOYSTICK_CALIBRATION */, 0xe116761c /* AUDIO_OPTIONS */, 0x617a4e0a /* USERNAME_OPTIONS */,
    0x8bd5060b /* JOYSTICK_PRECONFIG */, 0x95b2b627 /* JUKEBOX */, 0x147f8a59 /* the event tree */, 0x39c4c62c /* the credits */,
    // the third group (the user, 2026-11-27, "do the other screens"): the Challenge event's window over the event tree (its video,
    // bars and texts), an event's blurb and its reward over the tree, the language's window in Options, the language's flags
    // at the first start, the credits' text page. Not the EA legal page (0xdd4197c9, a picture of text: 4:3), nor the calibrate
    // screens (the port hides their row; the other is unreachable in retail: his word, not to be touched).
    0x492e86e9 /* the event's window */, 0xfd297fd4 /* an event's blurb */, 0xf1eed4cd /* its reward */, 0x632b068e /* LANGUAGE_OPTIONS */,
    0xadb8e59e /* the flags at the first start */, 0xbec7cd92 /* the credits' text */,
};
bool pc_wide_menu(u32 hash)
{
    if (!hash) return false;
    for (u32 h : kWideMenus)
        if (h == hash) return true;
    for (PcPage *pg : pages())
        if (page_hash(*pg) == hash) return true;
    return false;
}
// The windows over a screen, each a screen of its own (the question with two answers, with one, the list of a few rows, the memory
// card's message, the port's own question): over a wide menu the screen under them stays wide and they stand in the middle, their dark sheet across (the
// user, 2026-11-27: "the window in the middle").
bool pc_popup_screen(u32 hash)
{
    return hash == 0x037f3133 || hash == 0x74d2dfa2 || hash == 0xfd8a3b6d || hash == 0x9829bfab || hash == 0x0ce3f7ce || hash == kQuestionScreen;
}

// A wide menu's parts: its button hints at the bottom left (Help, Back, the port's Edit) by the screen's left edge, and the game's
// logo at the bottom right (the main menu's) by its right edge (the user, 2026-11-27: "the buttons' widgets at the screen's edge",
// "leave the logo at the right edge"; for all screens: "the hints at the bottom left by the left edge, the logo by the right where
// it is shown"). The rest stays in the 4:3 block, cut at its edges; what is not here is not by an edge. A hint is a text at the
// hints' height (the game's at 427 and 431, x 24 and 54; the port's 88 and 176 further on), not a row of the menu (the audio
// screen's last rows are at 403 and 439) and, on the credits, not a line of the credits running up (at 101).
static void wide_menu_parts(u32 project)
{
    const u32 logo = pc_hash("TITLE_SCREEN_TITLE");
    int hints = 0, screens = 0;
    for (u32 hash : kWideMenus)
        if (const u32 s = find_screen(project, hash)) {
            screens++;
            for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
                if (LW(o + 8) == logo) { native_menu_part(o, 1.0f); continue; }
                const float x = fl(o + 48), y = fl(o + 52);
                if (hash == 0xbec7cd92) continue;       // (the credits' text page: no hints, its lines run up past them)
                // (on the credits only what is left of 100, as its lines run up past the hints' row: and the port's Back by its name,
                // which stands at 113 / 142, else it stayed in the middle, far from Help: the user, 2026-11-28)
                const bool port_back = LW(o + 8) == pc_hash("PC_BACK_ICON") || LW(o + 8) == back_text_hash();
                if ((s8)LB(o + 40) != 1 || y < 400.0f || y > 445.0f || x >= (hash == 0x39c4c62c && !port_back ? 100.0f : 260.0f)) continue;
                if (pc_str(o + 16).rfind("MENUITEM", 0) == 0) continue;
                native_menu_part(o, 0.0f);
                hints++;
            }
        }
    for (PcPage *pg : pages())
        if (const u32 s = find_screen(project, page_hash(*pg))) {
            screens++;
            for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
                const float x = fl(o + 48), y = fl(o + 52);
                if ((s8)LB(o + 40) != 1 || y < 415.0f || y > 445.0f || x >= 260.0f || pc_str(o + 16).rfind("MENUITEM", 0) == 0) continue;
                native_menu_part(o, 0.0f);
                hints++;
            }
        }
    fprintf(stderr, "menus: %d wide menu screens, %d hints by the left edge\n", screens, hints);
}

// The track select screen on a wide picture (native.cpp, g_tracksel_now; the user, 2026-11-27: the track's picture "as on 4:3 in
// the middle", the figures and the rows "by the edges"). By the left edge (0): the track's figures and their labels (length,
// elevation, difficulty, the best times, the track's logo and its lines) and the hints. By the right edge (1): the time of day's
// column (its pictures, its frame, its arrows), the rows Laps / Time of Day. The selection's flash (5) as the text it copies. The track's picture (6) in
// the middle at its 4:3 size. The lap window and the "locked" window slide in as the car select's windows (2: their bands as the
// game has them, the same fractions as on 4:3; 3: their texts, arrows and lock at 4:3 size about their left ends). The sheets
// across the whole screen (the grid, its shadows, the mask over the picture's top, the locked mask) have no part; the rest (the
// thumbnails' film, its frame and arrows, the thumbnails) in the middle (0.5).
static void tracksel_parts(u32 project)
{
    const u32 s = find_screen(project, 0x15417b53);
    if (!s) return;
    static const char *const right[] = {"TOD_3PM", "TOD_NIGHT", "TOD_OVERCAST", "TOD_SUNSET", "TOD_FRAME", "MENUITEM_1", "MENUITEM_2",
                                        "UP_ARROW", "DOWN_ARROW"};
    static const char *const left[] = {"TRACK_LENGTH", "TRACK_ELEVATION", "TRACK_DIFFICULTY", "BEST_TOTAL_TIME", "BEST_LAP_TIME",
                                       "BEST_TOTAL_TIME_STATS", "BEST_LAP_TIME_STATS", "TRACK_LOGO", "DIVERBAR", "DIVIDER"};
    static const char *const bands[] = {"SELECTLAP_TOP", "SELECTLAP_BG", "SELECTLAP_TOPBAR", "SELECTLAP_LOWERBAR", "LOCKED_BG1",
                                        "BLURB_BOX", "BOOGLE",
                                        "LOCKED_BG2", "LOCKED_BOTTOMLINE", "LOCKED_MIDLINE", "LOCKED_TEXTPOLY", "LOCKEDHEAD_BGBLUE"};
    static const char *const window[] = {"POPUP_LINE_1", "LAP_COUNT", "LAP_LEFT_ARROW", "LAP_RIGHT_ARROW", "LOCKED", "LOCKED_HEADING",
                                         "LOCKED_TEXTTEST"};
    static const char *const across[] = {"MASK_THE_PICTURE", "GRID_SHADOW", "GRID", "LOCKED_MASK"};
    static const char *const picture[] = {"TRACK_IMAGE_BOO", "TRACK_IMAGE_XFADE"};
    auto in = [](const std::string &nm, const auto &list) {
        for (const char *x : list)
            if (nm == x) return true;
        return false;
    };
    int counts[5] = {};
    for (u32 ol = s + 32, o = LW(ol); o && o != ol; o = LW(o)) {
        const std::string nm = pc_str(o + 16);
        const float x = fl(o + 48), y = fl(o + 52);
        const bool text = (s8)LB(o + 40) == 1;
        float k = 0.5f;
        if (in(nm, across)) continue;
        if (in(nm, picture)) k = 6.0f;
        else if (in(nm, bands)) k = 2.0f;
        else if (in(nm, window)) k = 3.0f;
        else if (LW(o + 8) == kHighlightText) k = 5.0f;         // the flash: as the text it copies (the lap count too)
        else if (in(nm, right)) k = 1.0f;
        else if (in(nm, left) || (text && x < 100.0f && y < 400.0f)) k = 0.0f;
        else if (text && x < 260.0f && y >= 415.0f && y <= 445.0f) k = 0.0f;        // the hints at the bottom left
        native_menu_part(o, k);
        counts[k == 0.0f ? 0 : k == 1.0f ? 2 : k == 0.5f ? 1 : k == 6.0f ? 4 : 3]++;
    }
    fprintf(stderr, "menus: the track select screen on a wide picture: %d by the left edge, %d in the middle, %d by the right, %d in its "
            "windows, %d the picture\n", counts[0], counts[1], counts[2], counts[3], counts[4]);
    // The track's blurb (0xa744ba7b, a box at 140..640 with its texts over the track select): as its lap window, sliding in by the
    // same fractions (the box and its edge 2, the texts 3). native.cpp keeps the track select's frame while it is up.
    if (const u32 b = find_screen(project, 0xa744ba7b))
        for (u32 ol = b + 32, o = LW(ol); o && o != ol; o = LW(o))
            native_menu_part(o, (s8)LB(o + 40) == 1 ? 3.0f : 2.0f);
}

// The windows over the car select and the track select (the question, its one-answer kind, the short list, the memory card's
// message): as the car select's own windows, sliding in by the same fractions (the user's choice for the windows, 2026-11-27):
// their bands (the sheet, the title's bar, the lines, from 50..200 of 640) 2, their texts 3, the flash 5; the dark sheet over the
// whole screen (at 0) has no part and runs across. Only the car / track select read these (native.cpp: there the window keeps the
// screen's frame); over the main menu's screens they keep its rules, which leave a part above 1 alone.
static void window_parts(u32 project)
{
    int n = 0;
    for (u32 hash : {0x037f3133u, 0x74d2dfa2u, 0xfd8a3b6du, 0x9829bfabu, 0x0ce3f7ceu, kQuestionScreen})
        if (const u32 w = find_screen(project, hash))
            for (u32 ol = w + 32, o = LW(ol); o && o != ol; o = LW(o)) {
                const float x = fl(o + 48);
                if (LW(o + 8) == kHighlightText) native_menu_part(o, 5.0f), n++;
                else if ((s8)LB(o + 40) == 1) native_menu_part(o, 3.0f), n++;
                else if (x > 50.0f && x < 200.0f) native_menu_part(o, 2.0f), n++;
            }
    fprintf(stderr, "menus: the windows over the car and track select: %d objects\n", n);
}

// ---- the two players' car select: each half's own Next and Back ---------------------------------------------------------------
// The user, 2026-12-11: "two hints at the bottom of the car select, Next and Back, each half showing its own player's controls".
// The halves are two screens (0x18dc8e52 player 1's, the upper; 0x18dc8e53 player 2's, the lower: carsel_parts). Each gets the pair
// at its own bottom by the left edge, where one player's screen has Help and Back: Next (Cross) and Back (Triangle), copies of the
// screen's Help icon and word. Their icons are cells of the buttons' font of their own, the left stick's, which this screen does not
// show ('p' and 'v' player 1's, 'u' and 'q' player 2's: pc_paint_buttons paints each with its player's device). The screen's shared
// Help and Back, player 1's device, are hidden on this screen alone (carsel2p_frame). The pointer clicks either player's (mouse_frame:
// player 2's through the second port, mouse_press). Next is the game's own word (LanguageID 200151, the results' Next).
// The 550 Barchetta's icon in the car select strip (issue #74, 2026-12-21). An icon's frame is its class's colour: 0 navy, 1 orange,
// 2 silver, 3 green, 4 cyan; all 48 other cars' icons go so. The retail FRONTB gives THUMBNAIL_BARCHETTA, in all three car select
// screens, the F50's picture (THUMBNAIL_FERRARI, orange: class 1), while the car is class 2 (GLOBALB's CarTypeInfo, as the Spider and
// the Barchetta HP, whose THUMBNAIL_FERRARI_3 is silver). The strip's order is CarListSort's by class, so the orange icon stood
// among the silver ones. Its picture is made the Spider's, as FlailerBitmapChunk::ChangeTexture(uint32) does it: the hash, no
// TextureInfo yet, dirty. Only where the disc's own wrong one is (a mod's own picture stays); HP2_NATIVEEXACT keeps the PS2's.
static void barchetta_icon(u32 project)
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return;
    const u32 icon = pc_hash("THUMBNAIL_BARCHETTA"), wrong = pc_hash("THUMBNAIL_FERRARI"), right = pc_hash("THUMBNAIL_FERRARI_3");
    int n = 0;
    for (u32 hash : {0xb5074ab4u, 0x18dc8e52u, 0x18dc8e53u}) {
        const u32 s = find_screen(project, hash);
        const u32 o = s ? find_object(s, icon, 2) : 0;
        if (!o || LW(o + 80) != wrong) continue;
        SW(o + 80, right);                  // TextureHash
        SW(o + 84, 0);                      // pTextureInfo: found again by the hash
        SB(o + 43, 10);                     // DirtyFlag
        n++;
    }
    if (n) fprintf(stderr, "menus: the Barchetta's car select icon has its class's silver frame (%d screens)\n", n);
}

static const u32 kCarsel2P[2] = {0x18dc8e52u, 0x18dc8e53u};
static const char *const kC2pNames[2][4] = {{"PC_C2P_NEXT_ICON1", "PC_C2P_NEXT_TEXT1", "PC_C2P_BACK_ICON1", "PC_C2P_BACK_TEXT1"},
                                            {"PC_C2P_NEXT_ICON2", "PC_C2P_NEXT_TEXT2", "PC_C2P_BACK_ICON2", "PC_C2P_BACK_TEXT2"}};
static const char kC2pCells[2][2] = {{'p', 'v'}, {'u', 'q'}};       // Next, Back of each player: pcplatform.cpp's cells 16, 17, 19, 20
static u32 c2p_hash(int player, int which)
{
    static u32 h[2][4];
    if (!h[0][0])
        for (int p = 0; p < 2; p++)
            for (int k = 0; k < 4; k++) h[p][k] = pc_hash(kC2pNames[p][k]);
    return h[player][which];
}
// the screen's Help hint: its word (LanguageID 12000) and its icon (the font's 'k' on the word's line), in one screen
static bool help_icon(u32 o) { return (s8)LB(o + 40) == 1 && !LW(o + 96) && pc_str(o + 100) == "k"; }
static bool help_hint_of(u32 s, u32 &icon, u32 &word)
{
    icon = word = 0;
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o))
        if ((s8)LB(o + 40) == 1 && LW(o + 96) == 12000 && !word) word = o;
    for (u32 o = LW(s + 32); o && o != s + 32 && word; o = LW(o))
        if (help_icon(o) && std::fabs(fl(o + 52) - fl(word + 52)) < 20.0f && !icon) icon = o;
    return icon && word;
}
static void add_carsel2p_hints(u32 project)
{
    const u32 halves[2] = {find_screen(project, kCarsel2P[0]), find_screen(project, kCarsel2P[1])};
    if (!halves[0] || !halves[1] || find_object(halves[0], c2p_hash(0, 0), 1)) return;
    u32 icon = 0, word = 0;
    for (u32 hash : {kCarsel2P[0], kCarsel2P[1], 0xb5074ab4u})
        if (const u32 s = find_screen(project, hash); s && help_hint_of(s, icon, word)) break;
    if (!icon || !word) {
        fprintf(stderr, "menus: the two players' car select: no Help hint to copy, no hints of each player\n");
        return;
    }
    const float bottom = fl(word + 52) < 240.0f ? fl(word + 52) + 240.0f : fl(word + 52);      // (the lower half's)
    for (int p = 0; p < 2; p++) {
        const float dy = bottom - fl(word + 52) - (p == 0 ? 240.0f : 0.0f);      // player 1's at the bottom of the upper half
        for (int k = 0; k < 2; k++) {
            const u32 i = clone_object(halves[p], icon);
            SW(i + 8, c2p_hash(p, k * 2));
            set_fl(i + 52, fl(icon + 52) + dy);
            pc_call(fn::SetString, i, gstr(std::string(1, kC2pCells[p][k])));
            const u32 t = clone_object(halves[p], word, 16);
            SW(t + 8, c2p_hash(p, k * 2 + 1));
            set_fl(t + 52, fl(word + 52) + dy);
            SW(t + 96, 0);
            if (k == 1) set_text(t, "Back");     // (Next: carsel2p_frame)
            native_menu_part(i, 0.0f);
            native_menu_part(t, 0.0f);
        }
    }
    fprintf(stderr, "menus: the two players' car select: Next and Back for each player at %.0f and %.0f (Help at %.0f, %.0f)\n", bottom - 240.0f,
            bottom, fl(word + 48), fl(word + 52));
}

bool pc_carsel2p_hints()
{
    if (!g_pc_ctx || (!screen_visible(kCarsel2P[0]) && !screen_visible(kCarsel2P[1]))) return false;
    const u32 s = find_menu_screen(kCarsel2P[0]);
    return s && find_object(s, c2p_hash(0, 0), 1);
}

// each frame on that screen: the shared Help and Back hidden; each player's Back after their Next as the words' widths are now
static void carsel2p_frame()
{
    if (!pc_carsel2p_hints()) return;
    for (int p = 0; p < 2; p++) {
        const u32 s = find_menu_screen(kCarsel2P[p]);
        if (!s) continue;
        for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
            if ((s8)LB(o + 40) != 1 || (s8)LB(o + 41) != 1) continue;
            const u32 name = LW(o + 8);
            const bool shared = LW(o + 96) == 12000 || help_icon(o) ||
                                name == pc_hash("PC_BACK_ICON") || name == back_text_hash();
            if (shared) pc_call(fn::SetVisibility, o, 0);
        }
        const u32 ni = find_object(s, c2p_hash(p, 0), 1), nw = find_object(s, c2p_hash(p, 1), 1);
        const u32 bi = find_object(s, c2p_hash(p, 2), 1), bw = find_object(s, c2p_hash(p, 3), 1);
        // Next is the game's word (200151, the results' Next, by GetTranslatedString 0x21e560 in the game's language), which has its
        // button in its text ahead of the word, the results' Cross ("its icon is a letter of its own text": mouse_frame). The text
        // has no LanguageID (the game would draw it by that, button and all): the word alone, put again when it changes.
        if (nw) {
            const u32 src = pc_call(0x21e560, (u32)kHintNext);
            std::string t = src ? pc_str(src) : "Next";
            size_t i = 0;
            while (i < t.size() && ((u8)t[i] >= 0x80 || t[i] == ' ')) i++;
            t = i < t.size() ? t.substr(i) : "Next";
            static u32 put_on[2];
            static std::string put[2];
            if (put_on[p] != nw || put[p] != t) put_on[p] = nw, put[p] = t, pc_call(fn::SetString, nw, gstr(t));
        }
        if (ni && nw && bi && bw) hint_place(bi, bw, fl(nw + 48) + hint_step(nw, fl(nw + 48) - fl(ni + 48)));
    }
}

// ---- Next on the car select and the track select (Android) -----------------------------------------------------------------------
// The user, 2026-12-16, on the phone: "the car select has nothing to press Enter with: add a Next widget", then of the overlay's
// button made for it: "Next must be the game's own widget, not a Java button, and the same on the track select". A fourth hint
// after Back, as the jukebox's Shuffle is: copies of Back's icon and word; the icon is Cross's help character ('i': Cross, X or
// Enter by the device, pcplatform.cpp), the word the game's own Next (LanguageID 200151, next_hints_frame), by the left edge as the
// screens' other hints (native_menu_part 0). A tap or a click is Cross (mouse_frame). On Android alone: there the screens have no
// other way to Enter without a gamepad.
// The event tree (0x147f8a59, Challenge's) as well (2026-12-16, the menus gone over for a finger): its one row is a dummy off the
// screen, so neither a tap nor anything but Enter or Cross chose an event.
static const u32 kNextScreens[3] = {0xb5074ab4u, 0x15417b53u, 0x147f8a59u};     // the car select, the track select, the event tree
static void add_next_hints(u32 project)
{
#ifdef __ANDROID__
    static const u32 icon_hash = pc_hash("PC_NEXT_ICON"), word_hash = pc_hash("PC_NEXT_TEXT");
    for (u32 hash : kNextScreens) {
        const u32 s = find_screen(project, hash);
        const u32 icon = s ? find_object(s, pc_hash("PC_BACK_ICON"), 1) : 0, word = s ? find_object(s, back_text_hash(), 1) : 0;
        if (!icon || !word || find_object(s, word_hash, 1)) continue;
        const u32 i = clone_object(s, icon);
        SW(i + 8, icon_hash);
        set_fl(i + 48, fl(icon + 48) + 88.0f);
        set_text(i, "i");
        const u32 t = clone_object(s, word, 40);
        SW(t + 8, word_hash);
        SW(t + 96, 0);
        set_fl(t + 48, fl(word + 48) + 88.0f);
        set_text(t, "Next");
        native_menu_part(i, 0.0f);
        native_menu_part(t, 0.0f);
    }
    fprintf(stderr, "menus: Next after Back on the car select, the track select and the event tree\n");
#else
    (void)project;
#endif
}
// each frame: the word is the game's Next in the game's language, without the button its text has ahead of the word
static void next_hints_frame()
{
#ifdef __ANDROID__
    static const u32 word_hash = pc_hash("PC_NEXT_TEXT");
    static u32 put_on[3];
    static std::string put[3];
    for (int k = 0; k < 3; k++) {
        const u32 s = find_menu_screen(kNextScreens[k]);
        const u32 nw = s ? find_object(s, word_hash, 1) : 0;
        if (!nw) continue;
        const u32 src = pc_call(0x21e560, (u32)kHintNext);
        std::string t = src ? pc_str(src) : "Next";
        size_t i = 0;
        while (i < t.size() && ((u8)t[i] >= 0x80 || t[i] == ' ')) i++;
        t = i < t.size() ? t.substr(i) : "Next";
        if (put_on[k] != nw || put[k] != t) put_on[k] = nw, put[k] = t, pc_call(fn::SetString, nw, gstr(t));
    }
#endif
}

// One panel on every menu screen (the release repo's issue #113: "misaligned background boxes on menu screens"; the user, 2026-12-27: "even
// frames of the menus"). The disc has the panel of a menu put together by eye: the film at 141..639.9 x 73..341, the rows' covers at 140, 141,
// 142 or 143 and from 72 or 73 on, the shadow behind it all at 133, a dark strip left of the film; five units of the background between the
// red line over it (it ends at 68) and the film, two between the film and the help line's bar (from 343); the event tree's sheet
// at 140 x 64..344, its map at 142; the bar's white flash at 116..119 x 343..345 over a bar at 117 x 343. Here they are one panel, 141..640 x
// 68..343: from the red line to the help line's bar, with one left edge. The film is 2.6 % higher for it. The rows stay where they
// are: over the first cover comes a strip of what lies between the rows (it stays when the first row is highlighted, as those do; the
// highlight's lines go by the covers' boxes, so no cover changes its height but one that ends a panel with no such lines), and the last piece
// goes down to the bar. The covers' places across are where their rows' slide ends (tSlideInAnimation takes each to the first one's), so the
// words of a row whose cover was a unit off stand with the others' now. Only a screen that has the disc's own film where the disc has it: a
// mod's layout is left as it is. Last of the edits: the port's rows and pages are in place, and what goes by the pieces' heights
// (add_device_rows, slot_parts) finds the disc's.
static constexpr float kPanelLeft = 141, kPanelTop = 68, kPanelRight = 640, kPanelBottom = 343;
static bool near_to(float a, float b) { return std::fabs(a - b) < 0.01f; }
static bool stands(u32 o, float x, float y, float sx, float sy)
{
    return o && near_to(fl(o + 48), x) && near_to(fl(o + 52), y) && near_to(fl(o + 56), sx) && near_to(fl(o + 60), sy);
}
// A picture of w x h texels over a box (a hundredth more than the box: the game cuts a picture's size to whole units, RenderSingleFlailerBitmap)
static void put_over(u32 o, float x0, float y0, float x1, float y1, float w, float h)
{
    set_fl(o + 48, x0), set_fl(o + 52, y0);
    set_fl(o + 56, (x1 - x0 + 0.01f) / w), set_fl(o + 60, (y1 - y0 + 0.01f) / h);
    SB(o + 43, 5);
}

static void panel_shadow_and_flash(u32 s)
{
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o))      // (several of the name: the one behind the panel)
        if (LW(o + 8) == 0x67d295ca && stands(o, 133, 62, 32.5f, 19.688f)) set_fl(o + 48, kPanelLeft), set_fl(o + 56, 32.0f), SB(o + 43, 5);
    const u32 flash = find_object(s, 0x70a404ec, 2), bar = find_object(s, 0x5e11b599, 2);      // WHITEOUT_BAR, SCROLL_TEXT_CLIP
    if (flash && bar && std::fabs(fl(flash + 48) - fl(bar + 48)) < 3.5f && std::fabs(fl(flash + 52) - fl(bar + 52)) < 3.5f)
        set_fl(flash + 48, fl(bar + 48)), set_fl(flash + 52, fl(bar + 52)), SB(flash + 43, 5);
}

// a menu with the film, the rows' covers (MI_n_MASK) and what lies between them (BOTTOM_MASK)
static bool even_menu(u32 s)
{
    constexpr u32 kBetween = 0xaa5d7d3f;
    static u32 covers[16];
    if (!covers[0])
        for (int k = 0; k < 16; k++) covers[k] = pc_hash(("MI_" + std::to_string(k) + "_MASK").c_str());
    u32 film = 0, between = 0, first = 0, last = 0;
    std::vector<u32> bars;
    const auto high = [](u32 o) { return (float)(int)(16 * fl(o + 60)); };
    for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
        if ((s8)LB(o + 40) != 2) continue;
        if (LW(o + 80) == 0xc3f0caef && stands(o, 141, 73, 1.949f, 0.698f)) film = o;
        const bool lies_between = LW(o + 8) == kBetween;
        if (LW(o + 80) != kWhite16 || (!lies_between && std::find(covers, covers + 16, LW(o + 8)) == covers + 16)) continue;
        if (std::fabs(fl(o + 48) - kPanelLeft) > 3.5f || fl(o + 56) < 31.0f) continue;     // (a spare one off the screen)
        bars.push_back(o);
        if (lies_between && !between) between = o;
        if (fl(o + 52) + high(o) > kPanelBottom) continue;                                  // (a list's rows under its window)
        if (!first || fl(o + 52) < fl(first + 52)) first = o;
        if (!last || fl(o + 52) > fl(last + 52)) last = o;
    }
    if (!film || !first) return false;
    const float from = fl(first + 52);
    if (from > kPanelTop && from < 90.0f) {
        if (LW(first + 8) == kBetween) {
            set_fl(first + 60, (from + high(first) - kPanelTop) / 16), set_fl(first + 52, kPanelTop);
        } else if (between) {
            const u32 strip = clone_object(s, between);
            SW(strip + 8, pc_hash("PC_PANEL_TOP"));
            SB(strip + 41, 1);
            set_fl(strip + 52, kPanelTop), set_fl(strip + 60, (from - kPanelTop) / 16);
            bars.push_back(strip);
        }
    }
    if (last != first && fl(last + 52) + high(last) > 335.0f) set_fl(last + 60, (kPanelBottom - fl(last + 52)) / 16);
    for (u32 o : bars) set_fl(o + 48, kPanelLeft), SB(o + 43, 5);
    put_over(film, kPanelLeft, kPanelTop, kPanelRight, kPanelBottom, 256, 384);
    panel_shadow_and_flash(s);
    return true;
}

static void even_panels(u32 project)
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return;
    int n = 0;
    for (u32 hash : kWideMenus)
        if (const u32 s = find_screen(project, hash)) n += even_menu(s);
    for (PcPage *pg : pages())
        if (const u32 s = find_screen(project, page_hash(*pg))) n += even_menu(s);
    // The event tree: its sheet (BOTTOM_MASK, which the game takes for the box the tree is cut by) and its map (SPEED_TREE_BG)
    if (const u32 s = find_screen(project, 0x147f8a59)) {
        const u32 sheet = find_object(s, 0xaa5d7d3f, 2), map = find_object(s, 0x795a0667, 2);
        if (stands(sheet, 140, 64, 32, 17.5f) && map && near_to(fl(map + 48), 142) && near_to(fl(map + 52), 68)) {
            put_over(sheet, kPanelLeft, kPanelTop, kPanelLeft + 512, kPanelBottom, 16, 16);
            set_fl(map + 48, kPanelLeft), SB(map + 43, 5);
            panel_shadow_and_flash(s);
            n++;
        }
    }
    // An event's description over the tree, and the word that the last one is open: a box (BLURB_BOX, whose right edge the text is broken by:
    // it stays), its end (BOOGLE) and the picture of the last one
    for (u32 hash : {0xa744ba7bu, 0xfd297fd4u})
        if (const u32 s = find_screen(project, hash)) {
            const u32 box = find_object(s, 0x7ad2801e, 2), end = find_object(s, pc_hash("BOOGLE"), 2), picture = find_object(s, 0xd54d1318, 2);
            if (!stands(box, 140, 64, 30, 17.5f) || !stands(end, 620, 64, 1.25f, 17.5f)) continue;
            put_over(box, kPanelLeft, kPanelTop, 620, kPanelBottom, 16, 16);
            put_over(end, 620, kPanelTop, kPanelRight, kPanelBottom, 16, 16);
            if (stands(picture, 141, 73, 1.245f, 1.34f)) put_over(picture, kPanelLeft, kPanelTop, kPanelRight, kPanelBottom, 400, 200);
            n++;
        }
    // The credits: their two pictures, one coming up over the other, the box the lines are cut by, and the bar under them, a unit off
    if (const u32 s = find_screen(project, 0x39c4c62c)) {
        const u32 now = find_object(s, 0xf947e681, 2), next = find_object(s, 0x4ef4d164, 2), cut = find_object(s, 0xa94bd818, 2);
        const u32 bar = find_object(s, 0x5e11b599, 2);
        if (stands(now, 145, 73, 1.238f, 1.34f) && stands(next, 145, 73, 1.238f, 1.34f) && stands(cut, 144, 73, 31.25f, 16.75f)) {
            for (u32 o : {now, next}) put_over(o, kPanelLeft, kPanelTop, kPanelRight, kPanelBottom, 400, 200);
            put_over(cut, kPanelLeft, kPanelTop, kPanelLeft + 500, kPanelBottom, 16, 16);
            if (bar && near_to(fl(bar + 48), 118)) set_fl(bar + 48, 117), SB(bar + 43, 5);
            n++;
        }
    }
    fprintf(stderr, "menus: %d screens with one even panel\n", n);
}

static void add_hud_rows(u32 project);
static void port_edits(u32 tail)
{
    if (LW(tail + 8) != FRONTB_PROJECT) return;
    g_page_alloc = true;
    for (PcPage *pg : pages()) build_page(tail, *pg);
    add_question_window(tail);
    add_exit_row(tail);
    add_start_row(tail, kChallengeScreen, 4);
    add_start_row(tail, kBeTheCopScreen, 3);
    add_device_rows(tail);
    add_master_row(tail);
    add_sub_row(tail);
    add_hud_rows(tail);
    add_back_hints(tail);
    add_shuffle_hint(tail);
    if (!g_profiles_page.empty()) add_delete_hint(tail, g_profiles_page);
    // The layouts' screen (Joystick Config): Help's icon is the buttons' font's 'k' and Back's 'j', Circle's and Triangle's cells, which
    // the layouts themselves show as the gamepad's. There the hints have cells of their own, three of the sticks' ('p' Back, 'v'
    // Help, 'u' the button that edits a layout of the player's own): pc_paint_buttons.
    if (u32 lay = find_screen(tail, CONFIG_SCREEN)) {
        u32 help_icon = 0, help_word = 0;
        for (u32 o = LW(lay + 32); o && o != lay + 32; o = LW(o)) {
            if ((s8)LB(o + 40) != 1) continue;
            if (LW(o + 96) == 12000) help_word = o;
            else if (LW(o + 80) == 0xb85de386 && pc_str(o + 100) == "k" && fl(o + 52) > 400.0f) help_icon = o;
        }
        if (u32 o = find_object(lay, pc_hash("PC_BACK_ICON"), 1)) set_text(o, "p");
        if (help_icon) pc_call(fn::SetString, help_icon, gstr("v"));
        g_help_icon = help_icon;
        add_edit_hint(lay, help_icon, help_word);
        add_info_hint(tail, lay, help_word);
    }
    if (!g_profiles_page.empty()) add_name_grid(tail, g_profiles_page);
    for (PcPage *pg : pages()) if (pg->typing) add_name_grid(tail, pg->name);
    g_project_gen++;
    add_options_arrows(tail);
    roomy_highlight_texts(tail);
    carsel_parts(tail);
    barchetta_icon(tail);
    add_carsel2p_hints(tail);
    tracksel_parts(tail);
    add_next_hints(tail);
    window_parts(tail);
    wide_menu_parts(tail);
    even_panels(tail);
    g_page_alloc = false;
}

// The pause menu in the middle of the picture with the logo over it: on the PS2 it runs up to the right edge, the logo stands aside to the left.
// In Flailer's 640 across: the panel is 170 + 480 wide, the logo 296 x 0.6.
static void center_pause_menu(u32 project)
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return;
    u32 screen = find_screen(project, PAUSE_SCREEN);
    if (!screen) return;
    u32 list = screen + 32;
    for (u32 o = LW(list); o && o != list; o = LW(o)) {
        if ((s8)LB(o + 40) == 2 && LW(o + 80) == PAUSE_LOGO_TEXTURE) set_fl(o + 48, (640 - 296 * fl(o + 56)) / 2);
        else if (fl(o + 48) >= 100) set_fl(o + 48, fl(o + 48) - 90);    // not the fade over the whole screen
    }
}

void HOOK_LoaderFlailerChunk__FP6bChunk(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    orig(c);
    if (c.r[2].w[0] != 1) return;           // not a Flailer chunk
    u32 tail = LW(gp() - 22420);            // the project just appended
    if (tail != gp() - 22424) {
        on_project_loaded(tail);
        center_pause_menu(tail);
#ifdef HP2_DEBUGCAM
        photo_row_add(tail);
        photo_hint_add(tail);
#endif
        fov_row_add(tail);
        sub_row_add(tail);
    }
}

void HOOK_UnloaderFlailerChunk__FP6bChunk(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    orig(c);
    if (!find_project(FRONTB_PROJECT)) {
        free_pages();
        // (that clears every object's part, the song window's too, whose GLOBALB stays: given again. In a race a chunk unloads
        // after the start, and the race's results had the window in the 4:3 block: the user, 2026-12-11)
        chyron_parts();
        help_parts();
    }
#ifdef HP2_DEBUGCAM
    photo_clones_free();
#endif
    pause_clones_free();
    notices_hud_gone();
    if (g_hud_project && !find_project(g_hud_project)) g_hud_project = 0, native_hud_part(0, nullptr);
}

// the screens the game makes from its configs: ours go in before the screen list is built
void HOOK___17FlailerScreenList(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    static bool done;
    if (!done) {
        done = true;
#ifdef HP2_DEBUGCAM
        void pc_photo_boot();               // photomode.cpp: its guest blocks, now and not in a race
        pc_photo_boot();
#endif
        pc_settings_register();
        for (PcPage *pg : pages()) {
            u32 cfg = galloc(56);
            pc_call(fn::ConfigCtor, cfg, gstr_keep(pg->name), fn::OptionsCallback, page_hash(*pg), page_help_list());
        }
    }
    orig(c);
}

// the Options screen and our pages are tOptionsScreen objects
void HOOK___14tOptionsScreeni(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    u32 self = c.r[4].w[0], hash = c.r[5].w[0];
    grid_end(false, false);
    orig(c);
    u32 ret = c.r[2].w[0];
    if (hash == OPTIONS_SCREEN) {
        // NTSC hides item 7 (Languages): all seven slots are the port's rows
        pc_call(fn::GrayMenuItem, menuitem_hash(7), 1, hash);
        // the scroll stays: coming back, the game puts the highlight on the slot it had
        options_refresh();
    } else if (PcPage *pg = page_by_hash(hash)) {
        // the constructor hides MENUITEM_7 (NTSC has no language row): a page with seven rows needs it
        if (pg->rows.size() >= 7) pc_call(fn::GrayMenuItem, menuitem_hash(7), 1, hash);
        if (pg->on_open) {
            pg->on_open(*pg);
            if (pg->rows.size() >= 7) pc_call(fn::GrayMenuItem, menuitem_hash(7), 1, hash);     // (by the rows it has now, not those of before)
            // (its scroll kept: the game puts the highlight back on the slot it had, as on its own screens, so the rows stay as
            // they were and the highlight comes back to the last row used; page_refresh keeps it within the rows there are now.
            // It was set back to the top here, and the highlight came back on another row: the user, 2026-11-28)
            page_shape(*pg);
        }
        g_current_page = pg;
        g_current_self = self;
        pg->cur = 0;
        if (!pg->on_open)
            for (const PcRow &r : pg->rows)
                if (r.disabled) {
                    page_gray(*pg, true);       // a page with a row that can be greyed: the slots' states as they are now
                    break;
                }
        page_refresh(*pg);
    }
    (void)self;
    c.r[2].d[0] = sx32(ret);
}

void HOOK_HandleEvent__14tOptionsScreeniP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    u32 self = c.r[4].w[0], msg = c.r[5].w[0], data = c.r[6].w[0];
    u32 hash = LW(self);
    if (PcPage *pg = page_by_hash(hash)) {
        if (page_event(*pg, self, msg, data)) return;
    } else if (hash == OPTIONS_SCREEN && options_event(self, msg, data, c, orig)) {
        return;
    }
    orig(c);
}

static const int DISPLAY_SCROLL = 108;      // tDisplayOptionsScreen's tScrollingMenuList (mMenuScroller)

// ---- Options > HUD: Minimap Position and HUD Scale ------------------------------------------------------------------------
// The release repo's issue #68; the user, 2026-12-24: "between Zone Cams and Player 1 Options", in this order, Default / Bottom and
// Dynamic / 4:3. The game's Display screen (0x8bc68340, FRONTB) is a list of nine rows 37 apart, seven of them in sight. The new rows
// are MENUITEM_10 and _11, copies of Zone Cams and its value on the two places after it; the players' rows go two places down with
// their numbers, which the game's handler goes by (HandleEvent, 0x1f3a28), and Calibrate, which the port hides, to the same place as
// the last of them, so that the arrow down goes out at the list's end. The menu takes its rows by their numbers (FlailerMenu's
// constructor): menu_row_move puts the two where they are seen. It is done as the screen is made, before the game gives the menu
// the row it had, which it keeps by its place in the menu.
// The game's handler knows neither row: it gives the arrows, the value's flash and the help line nothing on them, and Left and Right
// change nothing. display_event does it, after the game's own.
static const u32 ZONE_CAM_STATE = 0x8fe4086b;
static const int DISPLAY_FLASH = 60, DISPLAY_ARROWS = 164, DISPLAY_BLURB = 196;     // mSelectionChangeAnimation, mLeftRightArrow, mBlurbyText
static const char *const kHudRow[2] = {"Minimap Position", "HUD Scale"};
static const char *const kHudBlurb[2] = {"The track map in a race for one player. Bottom: in the lower left corner.",
                                         "On a wide screen. Dynamic: the HUD at the edges. 4:3: the HUD in the middle, as on a 4:3 screen."};
static u32 hud_value_hash(int k)
{
    static const u32 h[2] = {pc_hash("PC_MINIMAP_POSITION"), pc_hash("PC_HUD_SCALE")};
    return h[k];
}
// which of the two a row is, -1 neither
static int hud_row(u32 item) { return item == menuitem_hash(10) ? 0 : item == menuitem_hash(11) ? 1 : -1; }

static void hud_rows_show()
{
    const u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, DISPLAY_SCREEN) : 0;
    const u32 map = s ? find_object(s, hud_value_hash(0), 1) : 0, scale = s ? find_object(s, hud_value_hash(1), 1) : 0;
    if (map) set_text(map, g_cfg.minimap_bottom ? "Bottom" : "Default (position)");
    if (scale) set_text(scale, g_cfg.hud_43 ? "4:3" : "Dynamic");
}

static void add_hud_rows(u32 project)
{
    const u32 s = find_screen(project, DISPLAY_SCREEN);
    if (!s || find_object(s, menuitem_hash(10), 1)) return;
    const u32 zone = find_object(s, menuitem_hash(6), 1), state = find_object(s, ZONE_CAM_STATE, 1);
    const u32 place[2] = {find_object(s, menuitem_hash(7), 1), find_object(s, menuitem_hash(8), 1)}, last = find_object(s, menuitem_hash(9), 1);
    if (!zone || !state || !place[0] || !place[1]) return;
    const float step = fl(place[1] + 52) - fl(place[0] + 52), under = fl(state + 52) - fl(zone + 52);
    for (int k = 0; k < 2; k++) {
        const u32 t = clone_object(s, zone, 40), v = clone_object(s, state, 40);
        SW(t + 8, menuitem_hash(10 + k));
        SW(v + 8, hud_value_hash(k));
        for (u32 o : {t, v}) SW(o + 12, LW(place[k] + 12)), SW(o + 96, 0);     // (slides in with its place's row; no LanguageID)
        set_fl(t + 52, fl(place[k] + 52));
        set_fl(v + 52, fl(place[k] + 52) + under);
        set_text(t, kHudRow[k]);
    }
    for (u32 o : place) set_fl(o + 52, fl(o + 52) + 2 * step), SB(o + 43, 5);
    if (last) set_fl(last + 52, fl(place[1] + 52)), SB(last + 43, 5);
    // the value's flash, a copy of its text, with room for the longer words (as roomy_highlight_texts does for the rows')
    if (const u32 flash = find_object(s, 0x1042eac3, 1); flash && LW(flash + 84) < 40) {
        clone_object(s, flash, 40);
        SW(flash + 8, 0);
    }
    hud_rows_show();
}

// A row of a screen's menu to its place in the menu's order, before another one (both by their objects' hashes)
static void menu_row_move(u32 hash, u32 row, u32 before)
{
    const u32 list = LW(gp() - 21324), node = list ? pc_call(0x16c888, list, hash) : 0;     // FlailerScreenList::FindScreen
    const u32 screen = node ? LW(node + 8) : 0, menu = screen && screen != node + 8 ? LW(screen + 8) : 0;
    u32 item = 0, next = 0;
    if (menu)
        for (u32 i = LW(menu); i && i != menu; i = LW(i)) {
            if (LW(i + 12) == row) item = i;
            else if (LW(i + 12) == before) next = i;
        }
    if (!item || !next) return;
    SW(LW(item + 4), LW(item)), SW(LW(item) + 4, LW(item + 4));     // out of its place, and in before the other
    const u32 last = LW(next + 4);
    SW(item, next), SW(item + 4, last);
    SW(last, item), SW(next + 4, item);
}

// The HUD's and Audio's rows out of sight stand on under the list's window, down to the hints at the bottom: the pointer takes only the
// next one past the window that can be chosen, as it did with the game's own rows (else on Back it would run the list to its end).
static bool list_row_far(u32 menu, u32 row)
{
    const u32 hash = LW(menu + 20), live = hash == DISPLAY_SCREEN || hash == AUDIO_SCREEN ? LW(gp() - 16888) : 0;
    if (!live || LW(live) != hash) return false;
    const u32 list = live + (u32)(hash == AUDIO_SCREEN ? AUDIO_SCROLL : DISPLAY_SCROLL);
    float up = 45.0f, down = 45.0f;
    if (hash == AUDIO_SCREEN && sub_row_stepped_over(8, LW(row + 8))) down += 37.0f;        // (Jukebox and Audio Mode, the greyed row between them)
    if (hash == AUDIO_SCREEN && sub_row_stepped_over(9, LW(row + 8))) up += 37.0f;
    return fl(row + 52) < fl(list + 12) - up || fl(row + 52) > fl(list + 16) + down;       // its TopOfVisibleArea, BottomOfVisibleArea
}

// Display: "Calibrate Display" lines the picture up on a TV (MENUITEM_9, the list's last)
void HOOK___21tDisplayOptionsScreeni(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 list = c.r[4].w[0] + DISPLAY_SCROLL, hash = c.r[5].w[0];
    orig(c);
    u32 ret = c.r[2].w[0];
    pc_call(fn::GrayMenuItem, menuitem_hash(9), 2, hash);
    if (const u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, hash) : 0; s && find_object(s, menuitem_hash(10), 1)) {
        pc_call(fn::ScrollSetVisibleArea, list, menuitem_hash(1), menuitem_hash(10));       // (the seventh row in sight is ours now)
        for (int k = 0; k < 2; k++)
            for (u32 o : {menuitem_hash(10 + k), hud_value_hash(k)}) pc_call(fn::ScrollAddObject, list, o);
        for (int k = 0; k < 2; k++) menu_row_move(hash, menuitem_hash(10 + k), menuitem_hash(7));
        hud_rows_show();
    }
    c.r[2].d[0] = sx32(ret);
}

// ---- Leaderboard: Time Only ------------------------------------------------------------------------------------------------
// The race's leaderboard shows, for 1.7 of every 8.3 seconds, the cars' names in place of the gaps, a driver's and a car's by turns. The
// release repo's issue #116 asks for the gaps alone: a third word of the game's row Leaderboard, in Options > HUD and in the pause's Display
// (the user, 2026-12-27: "Time Only"). To the game it is its On, mode 2, and the save keeps that; which of the two is meant is in hp2.ini
// (leaderboard_time_only), as Audio Mode's 5.1 Surround is. The names are left out where the HUD is drawn (HOOK_RenderHud, traffic.cpp).
// The game's step goes from Off to On and back whatever the direction; with a third word Left goes the other way round.
static const u32 kRaceDisplay = 0x31ab84;           // TheRaceParameters.GlobalDisplaySettings; +5 LeaderboardMode: 0 Off, 2 On (1, a Top 3, is never chosen)
static const int DISPLAY_SETTINGS = 100;            // the Options screen's own copy of it
static bool leaderboard_time_only(u32 settings) { return g_cfg.leaderboard_time_only && LB(settings + 5) == 2; }

void HOOK_CycleLeaderboardMode__22tGlobalDisplaySettingsi(Ctx &c, void (*orig)(Ctx &))
{
    const bool left = (s32)c.r[5].w[0] < 0, on = LB(c.r[4].w[0] + 5) == 2;
    const int was = g_cfg.leaderboard_time_only;
    if (on && was == (left ? 1 : 0)) {
        g_cfg.leaderboard_time_only = !was;         // between the two words of the game's one mode
        c.r[2].d[0] = 1;                            // (changed: the row's sound)
    } else {
        g_cfg.leaderboard_time_only = left && !on;  // from Off to the left is the last word
        orig(c);
    }
    if (g_cfg.leaderboard_time_only != was) pc_config_save();
}
void HOOK_RedrawLeaderboard__21tDisplayOptionsScreen(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0];
    if (leaderboard_time_only(self + DISPLAY_SETTINGS)) pc_call(fn::FlailerSetLanguageID, LW(self), 0x5610f2f4, PC_TEXT_TIME_ONLY);
    else orig(c);
}
void HOOK_DisplayLeaderboard__16PauseDisplayOpts(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0];
    if (leaderboard_time_only(kRaceDisplay)) pc_call(fn::FlailerSetLanguageID, LW(self + 96), 0x71a78ef4, PC_TEXT_TIME_ONLY);
    else orig(c);
}

// The player's own row there lies on a yellow strip in place of the dark one, and in a race of fewer than four cars it had neither (release repo's
// issue #141: a Knockout with police from its second race on). The PS2 has it so: Player::SetHudFeatures puts the four rows on by one variable, puts it
// out at the first row there is no car for, and then gives it to the strip too. So the strip goes by the first row, which every race has.
// Player: +768 what is shown, +1332 the rows' places, +1364 the strip. HP2_NATIVEEXACT keeps the PS2's.
void HOOK_SetHudFeatures__6PlayerUi(Ctx &c, void (*orig)(Ctx &))
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    const u32 kLeaderboard = 0x800000, kPlace = 0x200;      // (the rows are made anew when either changes)
    const u32 player = c.r[4].w[0], shown = c.r[5].w[0], changed = LW(player + 768) ^ shown;
    orig(c);
    if (exact || !(shown & kLeaderboard) || !(changed & (kLeaderboard | kPlace))) return;
    const u32 first_place = LW(player + 1332), strip = LW(player + 1364);
    if (!strip || !first_place || !LB(first_place + 41)) return;
    g_pc_ctx = &c;
    pc_call(fn::SetVisibility, strip, 1);
}

// The row's help line in Options > HUD: the port's word has its own
static void leaderboard_blurb(u32 self, u32 msg, bool was)
{
    const bool now = leaderboard_time_only(self + DISPLAY_SETTINGS);
    if (msg == 4 ? !now : now == was) return;
    if (now) blurb_text(self + DISPLAY_BLURB, "Time Only: the gaps stay on screen instead of switching to names.");
    else pc_call(fn::BlurbNewText, self + DISPLAY_BLURB, pc_call(fn::GetTranslatedString, 150703));   // "Show or hide the leaderboard."
    pc_call(fn::BlurbAnimate, self + DISPLAY_BLURB);
}

// Display's list ends at its row 9 for the game: HandleEvent (0x1f3a28) refuses Down only there (Param 1) and Up on row 1. With
// row 9 hidden (above), Down on row 8 went on to the menu's next row shown, row 1: the highlight went round to the top and the
// list slid back up, while the list's mask stayed on the bottom slot (it moves by Up and Down within the 7, it has no round).
// The user, 2026-11-28: "the selection frame sticks and the text highlight goes on, though we removed the round" on HUD. Now
// row 8 is the end, as row 9 was: Down refused there, as the game does at its own last row.
static void display_event(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], msg = c.r[5].w[0], data = c.r[6].w[0];
    const u32 item = msg <= 10 ? LW(data) : 0;
    const bool time_only = leaderboard_time_only(self + DISPLAY_SETTINGS);
    orig(c);
    if (msg == 9 && item == menuitem_hash(8)) SW(data + 8, 1);
    if (item == menuitem_hash(4) && (msg == 4 || msg == 6 || msg == 7)) leaderboard_blurb(self, msg, time_only);
    const int k = hud_row(item);
    if (k < 0) return;
    if (msg == 4) {                         // highlighted: its help line, its value's flash and arrows
        blurb_text(self + DISPLAY_BLURB, kHudBlurb[k]);
        pc_call(fn::BlurbAnimate, self + DISPLAY_BLURB);
        pc_call(0x2488d0, self + DISPLAY_FLASH, hud_value_hash(k));     // tHighlightAnimation::SetCurrentMenuItem
        pc_call(0x24a860, self + DISPLAY_ARROWS, hud_value_hash(k));    // tLeftRightArrowScroll::SetCurrentItem
    } else if (msg == 6 || msg == 7) {      // Left, Right (the game's handler has begun the flash)
        int &setting = k ? g_cfg.hud_43 : g_cfg.minimap_bottom;
        setting = !setting;
        pc_config_save();
        hud_rows_show();
        SW(data + 12, msg == 6 ? 1 : 2);
    }
}
void HOOK_HandleEvent__21tDisplayOptionsScreeniP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    game_list_event(c.r[4].w[0] + DISPLAY_SCROLL, c.r[5].w[0], c.r[6].w[0], c, orig, display_event);
}

// "<button> Edit" at the bottom of the layouts' screen (add_edit_hint): shown with a layout of the player's own only
static void config_edit_hint(bool show)
{
    const u32 s = find_menu_screen(CONFIG_SCREEN);
    if (!s) return;
    for (const u32 o : {find_object(s, pc_hash("PC_EDIT_ICON"), 1), find_object(s, pc_hash("PC_EDIT_WORD"), 1)})
        if (o && ((s8)LB(o + 41) == 1) != show) pc_call(fn::SetVisibility, o, show ? 1 : 0);
}

// The layouts' screen's Help with a layout of the player's own on it: the screen's own two lines (801601 Left / Right "Select
// controller configuration", 801602 "Back to Controller Options": the list at 0x31a668) and between them a line of the
// port's for the button that edits (the user, 2026-11-25: "do not forget to update the Help screen there"). The lines are
// LanguageIDs, and the game's table has no room for a new one (pcplatform.cpp, patch_language, can only replace), so the id
// is the port's own, the first free after the screen's, and GetTranslatedString (0x21e560: the id) answers it here. Its icon
// is the help character 0x93, the cell 'u' of the buttons' font: the same button as the hint at the bottom shows.
// The jukebox screen's Shuffle line is answered the same way (PC_HELP_SHUFFLE, jukebox.cpp puts it in that screen's list): its
// icon is 0x88, Square's cell 'h', which shows Square, X or Space by the device, as the hint at the bottom does.
// The screen's own Back line (801602) starts with Triangle's help character, 0x87: the cell 'j', which on this screen is the
// layout's Triangle, so the line showed a Triangle where the port's Back is Circle (issue #76). It gets the Back hint's own cell,
// 0x90 'p' (0x81 'b' in a font without the spare cells: the hint at the bottom has the same), in every language.
void HOOK_GetTranslatedString(Ctx &c, void (*orig)(Ctx &))
{
    const int id = (int)c.r[4].w[0];
    if (id >= kOwnHelpId && id < kOwnHelpId + (int)kOwnHelpMost) {      // a line that a page has in the Help panel (page_help)
        g_pc_ctx = &c;
        if (const u32 own = own_help_text(id)) {
            c.r[2].d[0] = sx32(own);
            return;
        }
    }
    if (const u32 of_host = lan_quit_question(id)) {                    // the pause menu's Quit Race, in a LAN race
        c.r[2].d[0] = sx32(of_host);
        return;
    }
    if (id == 801602) {
        orig(c);
        const int cells = pc_layout_hint_cells();
        const u32 src = c.r[2].w[0];
        if (cells < 0 || !src || LB(src) != 0x87) return;
        g_pc_ctx = &c;
        static u32 back;
        if (!back) back = pc_keep(256);
        std::string s = pc_str(src);
        s[0] = (char)(cells ? 0x90 : 0x81);
        memcpy(host(back), s.c_str(), std::min<size_t>(s.size() + 1, 255));
        SB(back + 255, 0);
        c.r[2].d[0] = sx32(back);
        return;
    }
    // (the Challenge menus' two: Cross's and Start's characters, as the game's "Advance to Car Select" has them; the last two are no Help lines but
    // words: the jukebox's mode of the port's, Audio Mode's and Leaderboard's)
    static const struct { int id; const char *icon, *words; } kLines[] = {
        {kHelpEdit, "\x93 ", "Edit the buttons of this layout"},
        {PC_HELP_SHUFFLE, "\x88 ", "Shuffle on/off"},
        {PC_HELP_NEXT_VALUE, "\x86 \x80 ", "On a setting: next value"},
        {PC_HELP_START_RACE, "\x86 \x80 ", "On Start Race: advance to Car Select"},
        {PC_HELP_ROW, "\x82 \x83 ", "Choose a row"},           // the pages' (page_help), with the game's own characters for each button
        {PC_HELP_CHANGE, "\x84 \x85 ", "Change the setting"},
        {PC_HELP_OPEN, "\x86 \x80 ", "Open or choose"},
        {PC_HELP_DELETE, "\x88 ", "Delete Profile"},
        {PC_HELP_BACK, "\x87 ", "Back"},
        {PC_HELP_EXIT, "\x87 ", "Exit"},
        {803005, "\x87 ", "Back"},                             // the letter grid's "Accept Name": Back leaves the name as it was here
        {PC_TEXT_BOTH_RACES, "", "Racing/Pursuit"},
        {PC_TEXT_SURROUND, "", "5.1 Surround"},
        {PC_TEXT_TIME_ONLY, "", "Time Only"},
        {PC_TEXT_DELIVERY, "", "Delivery"},                     // from here on Extras > More Challenge Modes' (challenge_modes.cpp)
        {PC_TEXT_RACES, "", "Races"},
        {PC_TEXT_RACES_HELP, "", "Set the number of races."},
        {PC_TEXT_TIME_TRIAL_HELP, "", "Beat the target lap time. You have three laps."},
        {PC_TEXT_DELIVERY_HELP, "", "Reach the finish within the target time."},
        {PC_TEXT_TOURNAMENT_HELP, "", "Points in every race. Finish in the top three overall."},
    };
    const int count = (int)(sizeof kLines / sizeof *kLines);
    int line = 0;
    while (line < count && kLines[line].id != id) line++;
    if (line == count) {
        orig(c);
        return;
    }
    g_pc_ctx = &c;
    static u32 text[sizeof kLines / sizeof *kLines];
    u32 &t = text[line];
    if (!t) t = pc_keep(128);
    // (the button that deletes is Square's on a gamepad, and on the keyboard the Delete key, 0x8e: pc_delete_hint has the same two)
    const char *const icon = id == PC_HELP_DELETE && window_input_kind() != 1 ? "\x8e " : kLines[line].icon;
    const std::string s = icon + tr(kLines[line].words);
    memcpy(host(t), s.c_str(), std::min<size_t>(s.size() + 1, 127));
    SB(t + 127, 0);
    c.r[2].d[0] = sx32(t);
}

// The layouts' screen shows a picture of the controller, the texture CONTROLLER<the layout's id>: 30 to 33 are the DualShock 2's. The four
// layouts of the triggers have the ids of the DualShock 1's old ones (20 to 22, with its picture) and a new one (34, with none). They are
// all a DualShock 2's here: its picture goes on after the game has set its own (0x144a28: a screen's object gets a texture by hash).
void HOOK_DrawScreen__20JoystickConfigScreen(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0];
    const ConfigPort whose(self);
    orig(c);
    pc_call(0x144a28, LW(self + 0x10), 0x0b2ad6df, pc_hash("CONTROLLER30"));
    // The layout's name is its letter, 'A' and its place in the list ("%c": FlailerSetString, 0x143e70, of the screen +16 and
    // the item +24): the game's own doing. The modern layout is the ninth, I, and the player's own the tenth, J, for both
    // players (the list as a player's screen reads it: HOOK_GetJoystickConfigs). A word there, "Custom", ran over the arrows.
    const bool own = pc_custom_layout(LW(self + 4));
    if (const u32 s = find_menu_screen(CONFIG_SCREEN)) {
        // The letter stands by its left edge, where the game's eight are all about one width; I and J are narrow and stood to
        // the left of the others' middle (the user's picture, 2026-11-25: "line I and J up as the other letters in this
        // space"). They are moved right by half of what they lack to the mean width of A to H (the font's own advances at the
        // object's size, as its GetWidth, 0x140d30, adds them). The object's own place is kept as it was first met.
        if (const u32 o = find_object(s, LW(self + 24), 1)) {
            static int gen = -1;
            static float home;
            if (gen != g_project_gen) gen = g_project_gen, home = fl(o + 48);
            float x = home;
            const u32 font = pc_port_layout(LW(self + 4)) ? pc_call(0x13fe18, LW(o + 80)) : 0;      // FindFont
            if (font) {
                const auto advance = [font](u32 ch) {
                    const u32 g = LW(font + 8 + ch * 4);
                    return g ? fl(g + 20) : 0.0f;
                };
                float mean = 0.0f;
                for (u32 ch = 'A'; ch <= 'H'; ch++) mean += advance(ch) / 8.0f;
                const float mine = advance(LB(o + 100));
                if (mine > 0.0f && mean > mine) x = home + (mean - mine) * fl(o + 56) / 2.0f;
            }
            if (fl(o + 48) != x) set_fl(o + 48, x), SB(o + 43, 5);
        }
        // Steering has two icons with a slash between them, the stick's (event 112: the object 0xcdf8d89a, shown with the
        // slash, 0x7f670764, only when there is one) and the D-pad's (111: 0xff20a4fb, next to the word). A layout where the
        // stick alone steers had the stick's icon far from the word, then the slash, then nothing (the same picture: "move
        // the Steering icon closer to the words and take the slash away"): its icon goes where the D-pad's would be.
        const u32 dpad = find_object(s, 0xff20a4fb, 1), stick = find_object(s, 0xcdf8d89a, 1), slash = find_object(s, 0x7f670764);
        if (dpad && stick && !LB(dpad + 100) && LB(stick + 100) && (s8)LB(stick + 41) == 1) {
            if (fl(dpad + 48) >= fl(stick + 48)) {
                pc_call(fn::SetString, dpad, gstr(pc_str(stick + 100)));
                pc_call(fn::SetVisibility, stick, 0);
            }
            if (slash) pc_call(fn::SetVisibility, slash, 0);
        }
        if (const u32 o = find_object(s, pc_hash("PC_INFO_TEXT"), 1)) {
            const bool show = LW(self + 4) == PC_MODERN_LAYOUT;
            if (((s8)LB(o + 41) == 1) != show) pc_call(fn::SetVisibility, o, show ? 1 : 0);
        }
    }
    {   // the hints' characters by the cells the buttons' font has for them (pc_layout_hint_cells); "edit" without a cell of
        // its own is Square's, which shows the gamepad's button whatever is in use
        static int cells = -2, gen = -1;
        const int now = pc_layout_hint_cells();
        const u32 s = now >= 0 && (now != cells || gen != g_project_gen) ? find_menu_screen(CONFIG_SCREEN) : 0;
        if (s) {
            cells = now, gen = g_project_gen;
            if (const u32 o = find_object(s, pc_hash("PC_BACK_ICON"), 1)) set_text(o, now ? "p" : "b");
            if (g_help_icon) pc_call(fn::SetString, g_help_icon, gstr(now ? "v" : "3"));
            if (const u32 o = find_object(s, pc_hash("PC_EDIT_ICON"), 1)) pc_call(fn::SetString, o, gstr(now ? "u" : "h"));
        }
    }
    config_edit_hint(own);
}

// JoystickConfigScreen::CycleConfiguration (0x23e448: this, the way): the next layout of the list, or the one before. The list
// is the screen's player's (HOOK_GetJoystickConfigs).
void HOOK_CycleConfiguration__20JoystickConfigScreenb(Ctx &c, void (*orig)(Ctx &))
{
    const ConfigPort whose(c.r[4].w[0]);
    orig(c);
}

void HOOK_SetInputMode__6Player16PlayerInputModes(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    {
        // Whose mode: the Player's controller port, +8 (the constructor, 0x175188: +8 the port, +16 the player's number; the
        // handlers below are added on that port). It was taken from +88 till 2026-11-18, and +88 is not a number but the zone
        // camera the player is in (RequestZone writes it, ClearZone clears it): with two players, who have no zones, it was 0
        // for both, so both wrote the first one's cell and the second one's was never written.
        const u32 player = c.r[4].w[0], who = LW(player + 8) & 1, mode = c.r[5].w[0];
        {   // speed.log: every change of a player's mode, with what the game decides it by (a tester's report, 0.14: the car's
            // controls gone after a zone camera in a chase). From: the mode the Player has (+196). The zone camera it is in
            // (+88: 1 and 2 are the frozen ones, mode 3), whether it is locked (+80: the finish, an arrest), the race's state
            // (RaceCoordinator, gp-22216: 3 racing, 6 paused) and who drives its car (Car +32: 1 a person, 2 the AI).
            static int told;
            const u32 was = LW(player + 196), car = LW(player + 4), rc = LW(gp() - 22216);
            if (was != mode && told < 3000)
                told++, fprintf(stderr, "input: port %u, mode %u to %u; zone %u, locked %u, race state %u, car driven by %d\n", who, was, mode,
                                LW(player + 88), LW(player + 80), rc ? LW(rc) : 99u, car ? (int)LW(car + 32) : -1);
        }
#ifdef HP2_DEBUGCAM
        {   // what the player did before a menu came up, the last mode that is no menu's (Photo Mode is for a pause opened from
            // driving: photomode.cpp); a menu that keeps the mode of driving (pc_hud_up) has it too
            // Mode 0 is only a passage (the pause's View Replay goes 1, 0, 7, the replay, then 7, 0, 1 back into the pause), and a
            // replay opened from a menu gives back, as it ends, what there was before that menu (the user, 2026-12-03: "after a
            // replay Photo Mode does not open": the pause came back with 0 noted). A pause in a replay keeps 7: no Photo Mode there.
            // One replay can be several stays in 7: the log of 2026-12-04 has 1, 0, 7, 0, 7, 0, 1 (the replay started again or
            // sent to a marker), and the second 7 took the noted 2 for good (the user: "after watching a replay even a few
            // seconds Photo Mode is inactive"). So what there was before the menu is kept through 7, 0 and 1 together, and let
            // go only when a mode of the race itself comes (2..6).
            extern int g_mode_before_menu[2];
            static int last_shown[2] = {-1, -1}, before_replay[2] = {-1, -1};
            const u32 was = LW(player + 196);
            if (mode == 7 && was != 7) {
                if (before_replay[who] < 0) before_replay[who] = last_shown[who] == 1 ? g_mode_before_menu[who] : -1;
                g_mode_before_menu[who] = 7;
            } else if (was == 7 && mode == 0) {
                if (before_replay[who] >= 0) g_mode_before_menu[who] = before_replay[who];
            } else if (mode != 0 && mode != 1 && mode != 7) {
                g_mode_before_menu[who] = (int)mode;
                before_replay[who] = -1;
            }
            if (mode != 0) last_shown[who] = (int)mode;
        }
#endif
        g_player_modes[who] = mode;
        g_player_mode = mode;
        if (pc_two_player_race()) {
            // the mode of a player who drives, if one does; else the first player's
            g_player_mode = g_player_modes[0];
            for (u32 m : g_player_modes)
                if (m == 2 || m == 3) g_player_mode = m;
        }
    }
    static const bool diag = getenv("HP2_DIAG") != nullptr;
    if (diag) fprintf(stderr, "input mode %u (player %08x)\n", g_player_mode, c.r[4].w[0]);
    const u32 player = c.r[4].w[0], asked = c.r[5].w[0];
    orig(c);
    {   // TEMP HP2_BUSTTEST=1: the Busted overlay (Player::StartBustedDisplay, 0x228f08) as the race starts, to see its 2D
        static const bool test = getenv("HP2_BUSTTEST") != nullptr;
        if (test && asked == 2) pc_call(0x228f08, player);
    }
    pc_paint_buttons();
}

// Player::DetermineInputMode (0x177608): every frame for each player (DetermineAllPlayersInputModes, from MainLoop). A safety net
// for a zone camera that has no end coming (a tester's report, 0.14: after the "look around" camera in a chase the car's controls
// were gone). A frozen zone (Player +88 is 1, Freeze, or 2, Preview: the byte table 0x330790) holds the player in mode 3, where the
// car has no controls, and it ends in one way only: World::UpdateWorldPaused (0x14d678) counts the world's pause (World +380) down
// by the real time step and, as it passes 0, calls the one call the world keeps (+396, +400), PlayerClearZone. RequestZone
// (0x177c88) sets that pause to the camera's length less a world step: 3 s for Freeze, for Preview what
// ZonePreviewCameraMover::Duration (0x1637c8) works out for the fly-by. A pause that is not above 0 from the start, or a call that
// is not there, never ends the zone: UpdateWorldPaused does nothing for it. That state held for half a second is ended here, with
// the game's own PlayerClearZone (the camera back, the time scale back, the zone 0), and written to speed.log.
static u32 g_player_car;
u32 pc_player_car() { return pc_racing() ? g_player_car : 0; }

// ---- the mirror's view for the car's own mirrors -----------------------------------------------------------------------
// The glass of the player's car shows the rear-view mirror's picture (native.cpp, mirror_glass_now), and the game makes that
// picture only while the HUD shows its mirror: Player::UpdateHud (0x17ecf0) works out the HUD's features (0x178da0: none before
// the start, in a zone camera, in a replay, with the mirror turned off in the pause menu's display options) and
// Player::SetHudFeatures (0x1796b0), where bit 0x1000 changes, calls Player::SetRearViewMirrorCameraMover (0x1767a8, player, on):
// that deletes the mover of the mirror's view (Player +212), then whatever mover is first in that view's list (the view's
// number is Player +28; the list is eView +60), and, if on, makes a new one for the player's car (48 bytes,
// RearViewMirrorCameraMover(view, car), 0x158f78) and keeps it in +212. A view with no mover is not drawn (eUpdateViewMode,
// 0x107ce0). The features in force are Player +768. So the glass was the game's plain grey until the race's start and then
// filled at once (the user, 2026-11-24).
//
// Here the view has a mover of the port's own while the glass wants the picture and the game has none there (one player,
// Reflections not the PS2's): made as the game makes its own, once the race's 3D is drawn with the player's car. It is NOT kept
// in Player +212: Player::UpdateNonGameState (0x180e60), before the start, takes any of +200, +212, +216, +220, +224 for "the
// player has a camera" and only without one begins the countdown's cameras and then the driving camera. The first try kept the
// game's own mover on through +212, and the camera stayed where the fly-by left it (the user, 2026-11-24: "the camera does not
// go to the race after the fly-by"). The game's own call deletes the port's mover as the first of the view's list, so the
// hook forgets it before the call, and makes it again after a call that turned the game's off. While the port's mover is the
// one there, the HUD's picture of the mirror (DisplayRVMs, 0x10edc8: a quad with the view's target for every mirror view that
// is on) is not drawn. The player's end (its destructor, 0x175bf0) deletes it first.
static bool g_mirror_closing;
static u32 g_mirror_mover, g_mirror_player;         // the port's mover of the mirror's view, and whose
static bool mirror_view_wanted(u32 player)
{
    return !g_mirror_closing && g_cfg.side_mirrors && g_cfg.reflections && pc_racing() && !pc_two_player_race() && player &&
           (LW(player + 8) & 1) == 0 && LW(player + 4) && LW(player + 28);
}

// the port's mover is still one of the view's (the game has not deleted it some way this file does not know)
static bool mirror_mover_alive(u32 player)
{
    if (!g_mirror_mover || !player || !LW(player + 28)) return false;
    const u32 head = pc_call(0x107c90, LW(player + 28)) + 60;          // eGetView(id): the list of its movers
    int n = 0;
    for (u32 m = LW(head); m && m != head && n < 16; m = LW(m), n++)
        if (m == g_mirror_mover) return true;
    return false;
}

static void mirror_mover_delete(u32 player)
{
    if (mirror_mover_alive(player)) {
        const u32 vt = LW(g_mirror_mover + 40);                         // the virtual destructor, as the game calls it
        pc_call(LW(vt + 12), g_mirror_mover + (u32)(s32)(s16)LH(vt + 8), 3);
    }
    g_mirror_mover = 0;
}

static void mirror_mover_make(u32 player)
{
    const u32 mem = pc_call(0x2577c0, 48, 0x2b3a00, 0, 16);            // bMalloc, with the game's own name for it
    if (!mem) return;
    g_mirror_mover = pc_call(0x158f78, mem, LW(player + 28), LW(player + 4));
    g_mirror_player = player;
    static int told;
    if (told < 4) told++, fprintf(stderr, "mirror: the mirror's view is on for the car's own mirrors (the HUD's mirror is off)\n");
}

static void mirror_view_frame(u32 player)
{
    if ((LW(player + 8) & 1) != 0) return;
    if (g_mirror_mover && g_mirror_player != player) g_mirror_mover = 0;       // (another race's: gone with it)
    if (g_mirror_mover && !mirror_mover_alive(player)) g_mirror_mover = 0;
    const bool wanted = mirror_view_wanted(player) && !LW(player + 212);
    // (the mover follows the car it was made for, +44: should the player's car ever be another one, it is made anew)
    if (g_mirror_mover && (!wanted || LW(g_mirror_mover + 44) != LW(player + 4))) mirror_mover_delete(player);
    if (wanted && !g_mirror_mover && native_player_car_drawn()) mirror_mover_make(player);
}

void HOOK_SetRearViewMirrorCameraMover(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 player = c.r[4].w[0];
    const bool off = c.r[5].w[0] == 0;
    if (player == g_mirror_player) g_mirror_mover = 0;      // the call deletes it: the first mover of the view's list
    orig(c);
    if (off && mirror_view_wanted(player) && !LW(player + 212) && native_player_car_drawn()) mirror_mover_make(player);
}

void HOOK_DisplayRVMs(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    if (g_mirror_mover && g_mirror_player && !LW(g_mirror_player + 212)) return;       // the view is on for the glass alone
#ifdef HP2_DEBUGCAM
    if (pc_photo_on()) return;              // Photo Mode: no HUD, its mirror neither
#endif
    orig(c);
}

// ---- the lights of the cars behind, with the mirror off ------------------------------------------------------------------
// The yellow lights of the HUD (Player::DrawTracker, 0x17c278: under the mirror, at the bottom of the screen without it) are
// the cars within 50 m whose Car +2192 is between -0.5 and 0.5. That number is written by the function at 0x135280 (car,
// position, direction), which RenderCars (0x124060) calls for every car of every view it draws, with the view's camera
// (+64 its place, +80 where it looks): (dot + 1) / 2 of the direction and the unit vector from the car to the camera, with
// the sign of their cross product's z. So -0.5..0.5 is "the camera looks at the car". eDisplayFrame draws the players' views
// and then the mirror's (views 1, 2, 3), the last one drawn wins, and with the mirror that is the view backward: the lights
// are the cars behind. With the mirror turned off its view has no mover and is not drawn, the player's own view is the last,
// and the lights showed the cars AHEAD (a tester, 2026-11-25: "they work backwards when it's turned off"; by this code the
// PS2 does the same). Where the port keeps the mirror's view on for the car's own mirrors (above) it never showed.
//
// Here, for one player, the number written in the player's view while the mirror's view is not drawn is made again with the
// camera the mirror would have (RearViewMirrorCameraMover::Update, 0x158ff8: the car's matrix transposed, turned a quarter
// about x and then about y, the car's place taken off, the three numbers at 0x334180 added to the translation): it looks
// against the matrix's first row, from the car's place (+80) less the first of those numbers along the second row, plus the
// second along the third row and the third along the first. Whatever else the function does stays the game's own, with the
// player's camera.
void HOOK_CarTrackerSide(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 car = c.r[4].w[0], place = c.r[5].w[0];
    orig(c);
    const u32 player = LW(gp() - 20928);                                // the first player
    if (!player || !car || LW(gp() - 20920) == 2) return;               // (two players have no such lights)
    const u32 own = LW(player + 4), view = 0x2c95b0 + LW(player + 24) * 128, mirror = 0x2c95b0 + LW(player + 28) * 128;    // eGetView
    if (!own || own == car || !LW(player + 24) || !LW(player + 28) || LW(view + 56) + 64 != place) return;
    const u32 target = LW(mirror + 48);
    if (LB(mirror + 4) && target && LW(target + 8)) return;             // the mirror's view is drawn after this one: its number stays
    const float off[3] = {fl(0x334180), fl(0x334184), fl(0x334188)};
    float at[3], look[3], to[3], len = 0.0f, dot = 0.0f;
    for (u32 i = 0; i < 3; i++) {
        const float fwd = fl(own + 144 + i * 4), across = fl(own + 160 + i * 4), up = fl(own + 176 + i * 4);
        at[i] = fl(own + 80 + i * 4) - off[0] * across + off[1] * up + off[2] * fwd;
        look[i] = -fwd;
        to[i] = at[i] - fl(car + 96 + i * 4);
        len += to[i] * to[i];
    }
    const float norm = sqrtf(look[0] * look[0] + look[1] * look[1] + look[2] * look[2]);
    len = sqrtf(len);
    if (!(len > 0.0f) || !(norm > 0.0f)) return;
    for (u32 i = 0; i < 3; i++) look[i] /= norm, to[i] /= len, dot += look[i] * to[i];
    float side = (dot + 1.0f) * 0.5f;
    if (look[0] * to[1] - look[1] * to[0] >= 0.0f) side = -side;
    set_fl(car + 2192, side);
}

void HOOK_PlayerDestructor(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 player = c.r[4].w[0];
    g_mirror_closing = true;
    if (player && player == g_mirror_player) {
        mirror_mover_delete(player);
        g_mirror_player = 0;
    }
    orig(c);
    g_mirror_closing = false;
}

void HOOK_DetermineInputMode__6Player(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 player = c.r[4].w[0];
    if (player && (LW(player + 8) & 1) == 0) g_player = player, g_player_car = LW(player + 4);     // the first player and their car, every frame
#ifdef HP2_DEBUGCAM
    void pc_debugcam_player(u32 player);                // debugcam.cpp, a trial build's
    if (player && (LW(player + 8) & 1) == 0) pc_debugcam_player(player);
#endif
    if (player) mirror_view_frame(player);
    if (player) {
        static u32 whose[2];
        static int lost[2];
        const u32 who = LW(player + 8) & 1, zone = LW(player + 88), world = LW(gp() - 22120);
        bool no_end = false;
        if (world && zone && zone < 16 && LB(0x330790 + zone) != 0) no_end = !(fl(world + 380) > 0.0f) || LW(world + 396) == 0;
        if (whose[who] != player) whose[who] = player, lost[who] = 0;
        lost[who] = no_end ? lost[who] + 1 : 0;
        if (lost[who] >= 30) {
            lost[who] = 0;
            fprintf(stderr, "input: port %u was left in zone camera %u with no end coming (the world's pause %g s, its call %08x): the zone is ended\n", who, zone,
                    (double)fl(world + 380), LW(world + 396));
            pc_call(0x177c80, player);          // PlayerClearZone(player)
        }
    }
    orig(c);
}

// ---- a help line too long for its place runs --------------------------------------------------------------------------
// The menus' help line is a tAnimatedBlurb: +0 its screen, +4 its text object (SCROLLING_TEXT: 100 characters, left-aligned at
// x 127, half the font's size), +148 the line (256 bytes), +412 its state (1 the old line fading, 2 the new one sliding in, 3
// at rest). Animate (0x249348), once a frame, prints the line into the object ("%s", FlailerPrintf) and slides it in. A line
// longer than the place simply went on past the screen's right edge and was cut there (the user's picture, 2026-11-24: "The
// slow motion key works. On a gamepad: both stick", and: "can these lines be a running line?").
// Here a line at rest that is wider than its place runs: it stands for three seconds, then moves left at an even pace until
// its end is in view, stands there for two seconds and starts again. A line that fits is not touched.
// The line runs as one piece (the user, 2026-12-01, after three tries that moved the object and printed what fitted of it: "the
// shift still goes in waves of pixels; what stops you making the line one element of the shader and turning that, not the
// letters?"). The game prints the whole line and the object stays where it is, so its letters come to the renderer the same every
// frame; the renderer moves them all at once by whole pixels of the picture and cuts the line to its place (native.cpp, the running
// lines: native_hud_whole). Before, each frame's letters were laid out anew from a moved object, each cut to the GS's sixteenths
// its own way, and that ran along the line as a wave whatever the step.
// The frontend's 2D is laid out 640 wide (a full-screen picture has the scale 1.2 of its 512), so the place is from the
// object's x to the screen's right edge at 640, less a margin. (The first try took 512 for that edge and cut lines that had
// always fitted: the user's second picture.) The widths are the font's own (FindFont, 0x13fe18; a glyph's advance at +20, as
// GetStringWidth, 0x144e28, adds them) with the font's kerning as the game lays a text out.
struct BlurbRun {
    std::string line;
    double since = 0;                       // when the line came to rest, or began to run, or reached its end
    int phase = 0;                          // 0 standing at its start, 1 running, 2 standing at its end
    int frames = 0;                         // the game's frames it has run for (a step each)
    float last_gone = 0;                    // `gone` a frame before, in pixels of the picture
    bool unclipped = false;                 // the object's own clip (+88 bit 0x10) taken off while it runs (blurb_clip_back)
    float home = 0;                         // the object's own x
    u32 obj = 0;
};
static std::map<u32, BlurbRun> g_blurb_runs;
// The object's own x, as it was when first met. The object is left moved by up to a letter when its screen closes in the middle
// of a run, and the next blurb made for it takes the x it finds for its home: without this the line would creep left, a little
// with every visit. By the object's address and what it is (a screen's objects stay where they are while its file is loaded;
// after another load the same object at the same address has the same x, and another object is another entry).
static std::map<u64, float> g_blurb_home;
// A text with a clip (+76 the clipping object's name, +88 bit 0x10) is cut by the game to that object's box as it is laid out
// (FlailerRenderManager::RenderObjectList, 0x145fc0; MaybeClipPoly, 0x141808): a running line's letters past it would never reach
// the renderer. While the line runs that clip is off (the renderer cuts the line to its place) and it is put back after.
static void blurb_clip_back(BlurbRun &r)
{
    if (!r.unclipped || !r.obj) return;
    SW(r.obj + 88, LW(r.obj + 88) | 0x10u);
    SB(r.obj + 43, 4);
    r.unclipped = false;
}

// ---- the two italic fonts with their widening pairs narrowed ----------------------------------------------------------------------
// The menus' heavy italic fonts (FRONTB's FONT_IMPACTBIG 0x2d213565, GLOBALB's FONT_HUD 0xa2d444f6) carry kerning by the thousand,
// set so that every two letters' black outlines just touch: on a slanted face that leaves wide holes where the closest point is a
// corner ("PRESS ENTER" on the title, E|S: the user, 2026-12-01, "isn't the gap between PRE and SS too large"). Setting every
// widening pair to 0 closed those and pushed T's bar into N (N|T needs its whole +6 for the outlines to touch: the user's next
// picture). So a widening pair of letters or digits is narrowed only as far as the two letters' light fills stay 4 of the font's
// pixels apart (what E|S of the title's FONT_HUD has at 0; 2, taken from the other font, ran N|T's outlines together, the user's
// third picture); tools/recomp/make_font_pairs.py measures that on the sheets once and writes the values to
// font_pairs.h. A pair is set only where the font in memory has the game's value, so another font (a mod's) keeps its own.
// The game adds a pair's number to the step before the second letter (Font::GetKerning, 0x140098, from FlailerTextChunk::Render:
// the second glyph's list, by the first character). A font as it is in memory: +0 the next in the list (head gp-13400), +8 the
// glyph of each character (256 pointers), +1032 its chunk (+8 the name's hash), +1040 its pairs, 8 bytes each: the first
// character, a float at +4. A glyph: +2 how many pairs (signed), +28 its first pair.
#include "font_pairs.h"
u32 pc_texture_crc(u32 info);
static void fonts_remade_apply();
static void ru_fonts_kern();
static std::set<u32> g_ru_kerned;           // the tables of pairs ru_fonts_kern wrote: left alone here
static void italic_fonts_narrow()
{
    fonts_remade_apply();                   // a remade font's layout first: its advances are the ones the line is laid out by
    ru_fonts_kern();                        // the Russian disc's fonts: pairs of the port's (they have none of their own)
    static std::map<u64, const FontPair *> table;          // font << 16 | first << 8 | second
    if (table.empty())
        for (const FontPair &p : kFontPairs) table[(u64)p.font << 16 | (u32)p.first << 8 | p.second] = &p;
    // the font's pairs -> one pair set here and its value there (a font loaded again has the game's value back), or 0: nothing to set
    static std::map<u32, std::pair<u32, float>> done;
    const u32 head = 0x3358f0 - 13400;
    int guard = 0;
    for (u32 f = LW(head); f && f != head && guard++ < 64; f = LW(f)) {
        const u32 chunk = LW(f + 1032), pairs = LW(f + 1040);
        if (!chunk || !pairs) continue;
        const u32 hash = LW(chunk + 8);
        if (hash != 0x2d213565 && hash != 0xa2d444f6) continue;
        if (g_ru_kerned.count(pairs)) continue;
        const auto was = done.find(pairs);
        if (was != done.end() && (!was->second.first || fl(was->second.first + 4) == was->second.second)) continue;
        u32 narrowed = 0, one = 0;
        float one_now = 0;
        for (u32 ch = 0; ch < 256; ch++) {
            const u32 g = LW(f + 8 + ch * 4);
            if (!g) continue;
            const s32 n = (s16)LH(g + 2);
            const u32 start = LW(g + 28);
            for (s32 k = 0; k < n && k < 4096; k++) {
                const u32 e = pairs + 8 * (start + (u32)k);
                const auto it = table.find((u64)hash << 16 | (u32)LB(e) << 8 | ch);
                if (it == table.end() || fl(e + 4) != it->second->was) continue;
                set_fl(e + 4, it->second->now);
                narrowed++, one = e, one_now = it->second->now;
            }
        }
        done[pairs] = {one, one_now};
        if (narrowed) fprintf(stderr, "menus: font %08x: %u widening pairs of letters narrowed (font_pairs.h)\n", hash, narrowed);
    }
}
// ---- remade fonts: a sheet in data\replace and its layout ------------------------------------------------------------------------
// A font's sheet drawn anew four times its size (work/nshots/fontx4/remake.py: the letters from the font files the game's were
// made from, Impact, Yearling, Arial) comes with font_<name>.metrics beside font_<name>.png: each glyph's rectangle on the new
// sheet, and its advance. The game's font tool put each glyph's ink a few pixels in from its cell and made the advance the ink's
// width and a margin, which gave even gaps; the new glyph's ink starts where the game's did and its advance changes by as much as
// its ink is wider or narrower (to a quarter of a pixel), so the gaps stay as even. Taking the game's rectangles and advances for
// the sharp letters (the first try) put each letter where the old one's middle had been: the user, 2026-12-02, "the letters are
// uneven ... the gaps are off", a gap of 3 next to one of 8. The kerning stays the game's (and italic_fonts_narrow's).
// Lines: "hp2font 1 <font hash> <sheet w> <sheet h>", "g <char> <the game's advance> <x> <y> <w> <h> <advance>" (the sheet's
// pixels at the game's size: FlailerTextChunk::RenderCharacter, 0x141a98, divides them by the texture's size at +1048/+1052),
// "k <first> <second> <the game's value> <value>". Set only on a font whose every advance is the game's (not a mod's), and only
// when the picture is there too and a whole multiple of the game's. A glyph in memory: +4 x, +8 y, +12 w, +16 h, +20 advance;
// the font's +1060 is the widest advance over the string at 0x2af1a0 (Font::Font, 0x13ffa8, by 0x1401d8), made again.
struct RemadeGlyph { u32 ch; float was, x, y, w, h, adv; };
// The game's own rectangle and advance of each glyph set here, by the glyph's address: the port's key icons copy letters out of the
// game's sheet in memory (pcplatform.cpp, Cell::text), which is the small one, so they go by these (the remade rectangles are on
// the large picture only the GPU has: the icons came out as scraps of the wrong letters, the user's picture of 2026-12-02).
static std::map<u32, std::array<float, 5>> g_glyph_game;
bool pc_glyph_game(u32 glyph, float out[5])
{
    const auto it = g_glyph_game.find(glyph);
    if (it != g_glyph_game.end()) {
        for (int i = 0; i < 5; i++) out[i] = it->second[i];
        return true;
    }
    for (int i = 0; i < 5; i++) out[i] = fl(glyph + 4 + 4 * i);
    return false;
}
struct RemadePair { u32 first, second; float was, now; };
struct RemadeFont { u32 hash = 0, crc = 0; std::string name; std::vector<RemadeGlyph> g; std::vector<RemadePair> k; bool told = false; };
// a .metrics as text (and its picture's size, from its PNG header: the width and height at 16) -> the font, or false
static bool remade_font_parse(const std::string &text, const u8 *png_head, size_t png_bytes, RemadeFont &rf)
{
    int sw = 0, sh = 0, version = 0;
    size_t at = 0;
    bool first = true, ok = true;
    while (ok && at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        if (first) {
            ok = sscanf(line.c_str(), "hp2font %d %x %d %d", &version, &rf.hash, &sw, &sh) == 4 && version == 1;
            first = false;
            continue;
        }
        RemadeGlyph g;
        RemadePair k;
        if (line[0] == 'g' && sscanf(line.c_str() + 1, "%u %f %f %f %f %f %f", &g.ch, &g.was, &g.x, &g.y, &g.w, &g.h, &g.adv) == 7 && g.ch < 256) rf.g.push_back(g);
        else if (line[0] == 'k' && sscanf(line.c_str() + 1, "%u %u %f %f", &k.first, &k.second, &k.was, &k.now) == 4) rf.k.push_back(k);
    }
    const u8 *h = png_head;
    const bool read = h && png_bytes >= 24;
    const int pw = read ? h[16] << 24 | h[17] << 16 | h[18] << 8 | h[19] : 0, ph = read ? h[20] << 24 | h[21] << 16 | h[22] << 8 | h[23] : 0;
    return ok && !first && !rf.g.empty() && sw > 0 && sh > 0 && pw % sw == 0 && ph % sh == 0 && pw / sw == ph / sh && pw / sw >= 1;
}
static std::vector<RemadeFont> remade_fonts_load()
{
    std::vector<RemadeFont> out;
    namespace fs = std::filesystem;
    const char *env = getenv("HP2_REPLACE");
    std::error_code ec;
    const fs::path dir = env && *env ? fs::path(env) : fs::path(host_exe_dir()) / "data" / "replace";
    std::set<std::string> pictures;     // the PNGs there, lower case, without .png: a built-in sheet gives way to one of its name
    if (fs::is_directory(dir, ec))
        for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string stem = it->path().stem().string();
            for (char &ch : stem) ch = (char)tolower((unsigned char)ch);
            if (it->path().extension() == ".png") pictures.insert(stem);
            if (it->path().extension() != ".metrics") continue;
            RemadeFont rf;
            rf.name = it->path().stem().string();
            // font_x@<crc>.metrics: for the sheet of that crc only (the Russian disc's fonts have the US ones' hashes, and one of them
            // the same advances too)
            if (const size_t at = rf.name.rfind('@'); at != std::string::npos) rf.crc = (u32)strtoul(rf.name.c_str() + at + 1, nullptr, 16);
            std::string text;
            if (FILE *f = fopen(it->path().string().c_str(), "rb")) {
                char buf[4096];
                for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
                fclose(f);
            }
            fs::path png = it->path();
            png.replace_extension(".png");
            u8 hdr[24] = {};
            FILE *pf = fopen(png.string().c_str(), "rb");
            const size_t got = pf ? fread(hdr, 1, sizeof hdr, pf) : 0;
            if (pf) fclose(pf);
            if (!remade_font_parse(text, hdr, got, rf)) {
                fprintf(stderr, "menus: %s: no layout taken (the file or its picture %s is not as it should be)\n", it->path().string().c_str(), png.string().c_str());
                continue;
            }
            out.push_back(std::move(rf));
        }
    if (!out.empty()) fprintf(stderr, "menus: %zu remade fonts in %s\n", out.size(), dir.string().c_str());
    // the port's own (port_fonts.h), after the files: one gives way to a picture of its name in data\replace, with or without the crc
    size_t own = 0;
    for (const PortFont &pf : kPortFonts) {
        char exact[48];
        snprintf(exact, sizeof exact, "%s@%08x", pf.name, pf.crc);
        if (!pf.metrics || pictures.count(pf.name) || pictures.count(exact)) continue;
        const uint8_t *m, *p;
        size_t mn, pn;
        if (!host_resource(pf.metrics, m, mn) || !host_resource(pf.png, p, pn)) continue;
        RemadeFont rf;
        rf.name = exact;
        rf.crc = pf.crc;
        if (!remade_font_parse(std::string((const char *)m, mn), p, pn, rf)) {
            fprintf(stderr, "menus: the port's %s: no layout taken\n", pf.metrics);
            continue;
        }
        out.push_back(std::move(rf));
        own++;
    }
    if (own) fprintf(stderr, "menus: %zu of the port's remade fonts\n", own);
    return out;
}
static void fonts_remade_apply()
{
    static std::vector<RemadeFont> fonts = remade_fonts_load();
    if (fonts.empty()) return;
    const u32 head = 0x3358f0 - 13400;
    int guard = 0;
    for (u32 f = LW(head); f && f != head && guard++ < 64; f = LW(f)) {
        const u32 chunk = LW(f + 1032);
        if (!chunk) continue;
        const u32 hash = LW(chunk + 8);
        u32 sheet = 0;
        bool sheet_known = false;
        for (RemadeFont &rf : fonts) {
            if (rf.hash != hash) continue;
            if (rf.crc) {
                // the font's TextureInfo, which Font::Font asks for at once (GetTextureInfo__4Font, 0x1400f8, keeps it at +1044)
                if (!sheet_known) {
                    // summed once per sheet in memory (this runs before every line laid out): by the font, its TextureInfo's
                    // pixels and palette
                    static std::map<u32, std::pair<u64, u32>> known;
                    const u32 info = LW(f + 1044);
                    const u64 key = info ? (u64)LW(info + 0x90) << 32 | LW(info + 0x94) : 0;
                    auto it = known.find(f);
                    if (it == known.end() || it->second.first != key) it = known.insert_or_assign(f, std::make_pair(key, pc_texture_crc(info))).first;
                    sheet = it->second.second, sheet_known = true;
                }
                if (sheet != rf.crc) continue;
            }
            const RemadeGlyph &mark = rf.g[0];
            const u32 mg = LW(f + 8 + mark.ch * 4);
            if (!mg || (fl(mg + 4) == mark.x && fl(mg + 8) == mark.y && fl(mg + 20) == mark.adv)) break;     // set already
            bool same = true;
            for (const RemadeGlyph &g : rf.g) {
                const u32 gl = LW(f + 8 + g.ch * 4);
                if (!gl || fl(gl + 20) != g.was) { same = false; break; }
            }
            if (!same) {
                if (!rf.told) fprintf(stderr, "menus: font %08x is not the game's: %s.metrics left out\n", hash, rf.name.c_str()), rf.told = true;
                continue;                   // another file for this hash may be the one for it
            }
            for (const RemadeGlyph &g : rf.g) {
                const u32 gl = LW(f + 8 + g.ch * 4);
                g_glyph_game[gl] = {fl(gl + 4), fl(gl + 8), fl(gl + 12), fl(gl + 16), fl(gl + 20)};
                set_fl(gl + 4, g.x), set_fl(gl + 8, g.y), set_fl(gl + 12, g.w), set_fl(gl + 16, g.h), set_fl(gl + 20, g.adv);
            }
            const u32 pairs = LW(f + 1040);
            u32 kset = 0;
            for (const RemadePair &k : rf.k) {
                const u32 gl = k.second < 256 ? LW(f + 8 + k.second * 4) : 0;
                if (!gl || !pairs) continue;
                const s32 n = (s16)LH(gl + 2);
                const u32 start = LW(gl + 28);
                for (s32 i = 0; i < n && i < 4096; i++) {
                    const u32 e = pairs + 8 * (start + (u32)i);
                    if (LB(e) == (k.first & 0xff) && fl(e + 4) == k.was) { set_fl(e + 4, k.now); kset++; break; }
                }
            }
            float widest = 0;
            for (u32 s = 0x2af1a0, guard2 = 0; LB(s) && guard2 < 256; s++, guard2++)
                if (const u32 gl = LW(f + 8 + LB(s) * 4)) widest = std::max(widest, fl(gl + 20));
            set_fl(f + 1060, widest);
            fprintf(stderr, "menus: font %08x laid out by %s.metrics (%zu glyphs, %u pairs)\n", hash, rf.name.c_str(), rf.g.size(), kset);
            break;
        }
    }
}
void pc_fonts_remade() { fonts_remade_apply(); }

// ---- the Russian disc's fonts: kerning of their own --------------------------------------------------------------------------------
// The Russian disc's fonts keep the USA ones' tables of pairs (Font +1040, the chunk's +16 their number) but every glyph's count
// (+2) is 0, so the game lays them out by advances alone: the outlines run over each other in one pair and stand apart in the next
// ("Выйти из игры?" with ? over ы, "детализац ии" after the tail of ц, the user's pictures of 2026-12-08). Fitting each letter's
// advance instead (the try before this) moved a letter with one bad neighbour away from all of them ("НАЖ МИТЕ", too wide). So
// here each font gets pairs of its own, measured on the port's x4 sheets for the Russian texts' letter pairs: the eye's gap brought
// to the font's middle, the outlines kept from running into the fills (work/nshots/fontx4/ru_hud/ru_kern.py -> font_kern_ru.h).
// Written once a font is in memory, from the table's start, each glyph's list (+28 its first pair, +2 how many) after the one
// before: only to a font whose sheet is the one measured (by crc) and whose every glyph has no pairs (the disc's as it is), and
// only as many as its table holds. A pair: the first character at +0 (a word), the value at +4 (Font::GetKerning, 0x140098).
#include "font_kern_ru.h"
static void ru_fonts_kern()
{
    static std::map<u32, std::vector<const RuKern *>> by_font;     // by the font's hash, in the header's order (second, first)
    if (by_font.empty())
        for (const RuKern &k : kRuKern) by_font[k.font].push_back(&k);
    static std::map<u32, std::pair<u64, u32>> crc_of;               // by font: its TextureInfo's pixels and palette, the sheet's crc
    const u32 head = 0x3358f0 - 13400;
    int guard = 0;
    for (u32 f = LW(head); f && f != head && guard++ < 64; f = LW(f)) {
        const u32 chunk = LW(f + 1032), pairs = LW(f + 1040);
        if (!chunk || !pairs) continue;
        const auto it = by_font.find(LW(chunk + 8));
        if (it == by_font.end()) continue;
        const std::vector<const RuKern *> &list = it->second;
        const u32 mark = LW(f + 8 + list.front()->second * 4u);
        if (!mark || LH(mark + 2) != 0) continue;                   // written already, or a font with pairs of its own
        bool none = true;
        for (u32 ch = 0; ch < 256 && none; ch++)
            if (const u32 g = LW(f + 8 + ch * 4)) none = LH(g + 2) == 0;
        if (!none || list.size() > LW(chunk + 16)) continue;
        const u32 info = LW(f + 1044);
        const u64 key = info ? (u64)LW(info + 0x90) << 32 | LW(info + 0x94) : 0;
        auto c = crc_of.find(f);
        if (c == crc_of.end() || c->second.first != key) c = crc_of.insert_or_assign(f, std::make_pair(key, pc_texture_crc(info))).first;
        if (c->second.second != list.front()->crc) continue;
        u32 at = 0, set = 0;
        for (size_t i = 0; i < list.size();) {
            const u8 second = list[i]->second;
            size_t j = i;
            while (j < list.size() && list[j]->second == second) j++;
            if (const u32 g = LW(f + 8 + second * 4u)) {
                SW(g + 28, at);
                for (size_t q = i; q < j; q++) {
                    const u32 e = pairs + 8 * (at + (u32)(q - i));
                    SW(e, list[q]->first);
                    set_fl(e + 4, list[q]->value);
                }
                at += (u32)(j - i), set += (u32)(j - i);
            }
            i = j;
        }
        // the counts last, the mark's among them (a font met half written is not taken for done)
        for (size_t i = 0; i < list.size();) {
            const u8 second = list[i]->second;
            size_t j = i;
            while (j < list.size() && list[j]->second == second) j++;
            if (const u32 g = LW(f + 8 + second * 4u)) SH(g + 2, (u16)(j - i));
            i = j;
        }
        g_ru_kerned.insert(pairs);
        fprintf(stderr, "menus: font %08x (sheet %08x): %u pairs of the port's (font_kern_ru.h)\n", LW(chunk + 8), list.front()->crc, set);
    }
}

// the kerning the game adds before glyph g after the character prev (Font::GetKerning), times the text's scale
static float font_kerning(u32 font, u32 prev, u32 g)
{
    if (!font || !g) return 0;
    const u32 pairs = LW(font + 1040);
    const s32 n = (s16)LH(g + 2);
    const u32 start = LW(g + 28);
    for (s32 k = 0; pairs && k < n && k < 4096; k++)
        if (LB(pairs + 8 * (start + (u32)k)) == (prev & 0xff)) return fl(pairs + 8 * (start + (u32)k) + 4);
    return 0;
}

// Where the game puts letter i of a line, and its pen moved on past it (FlailerTextChunk::Render): the letter stands the pair's kerning
// times the scale after the pen (none past 80), and the pen goes on by the scale times the advance and that same kerning, which has the
// scale in it already.
static float letter_left(u32 font, const char *s, size_t i, float scale, float &pen)
{
    const u32 glyph = LW(font + 8 + (u8)s[i] * 4);
    if (!glyph) return pen;
    float k = i ? font_kerning(font, (u8)s[i - 1], glyph) * scale : 0.0f;
    if (std::fabs(k) > 80.0f) k = 0;
    const float left = pen + k;
    pen += scale * (fl(glyph + 20) + k);
    return left;
}
// The width of a text as the game lays it out: to the right end of the letter that reaches farthest, not to where the next would stand.
static float text_width(u32 font, const char *s, size_t n, float scale)
{
    float pen = 0, right = 0;
    for (size_t i = 0; i < n; i++) {
        const u32 glyph = LW(font + 8 + (u8)s[i] * 4);
        const float left = letter_left(font, s, i, scale, pen);
        if (glyph) right = std::max(right, left + fl(glyph + 12) * scale);
    }
    return right;
}

// The slide in of a line too long for its place (issue 85 of the release repo, 2026-12-21). Animate prints the whole line once,
// as the slide begins (stage 2, or straight from 1 in the same call), and moves it from x 650 to its place (DesiredXPos, +404, 127);
// the help line has no clip of the game's (SCROLLING_TEXT's +88 is 2 on every screen of FRONTB: RenderObjectList clips a text only
// with bit 0x10, which nothing sets on it), so every letter is laid out. ePoly::Render gives the GS its X in 16 bits of sixteenths:
// past 4096 a letter comes back from the left edge, and the one across that point spans the screen (Cockpit View's 241 letters end at
// 3064 of 640 at x 650, GS x 4243; the menus' 2D is 0.8 of 640 from 1792). So while the line is not at rest the game is given only
// what the slide can show: the letters up to the screen's edge at 640 from its place, and one more; the rest is past that edge in
// every picture of the slide. The line itself (+148) is put back after the call, whatever the call did.
static size_t blurb_slide_keep(u32 font, const char *line, size_t len, float scale, float edge)
{
    float pen = 0;
    for (size_t i = 0; i < len; i++)
        if (letter_left(font, line, i, scale, pen) >= edge) return i + 1;       // this one starts past the edge: kept too, the rest left out
    return len;
}

void HOOK_BlurbAnimate(Ctx &c, void (*orig)(Ctx &))
{
    const u32 blurb = c.r[4].w[0];
    u32 cut = 0;                            // where a NUL was put in the line for the call (blurb_slide_keep), and what was there
    u8 cut_was = 0;
    if (blurb && LW(blurb + 412) != 3 && !LW(blurb + 416)) {
        g_pc_ctx = &c;
        const u32 o = pc_call(0x143d50, LW(blurb), LW(blurb + 4), 1);
        const u32 f = o ? pc_call(0x13fe18, LW(o + 80)) : 0;
        const char *line = (const char *)host(blurb + 148);
        const size_t len = strnlen(line, 255);
        const float scale = o ? fl(o + 56) : 0.0f, edge = 640.0f - fl(blurb + 404);
        if (f && scale > 0 && len > 1 && edge > 0) {
            italic_fonts_narrow();
            const size_t keep = blurb_slide_keep(f, line, len, scale, edge);
            if (keep < len) cut = blurb + 148 + (u32)keep, cut_was = LB(cut), SB(cut, 0);
        }
    }
    orig(c);
    if (cut) SB(cut, cut_was);
    if (!blurb || LW(blurb + 412) != 3) {
        if (blurb) {                        // the line is changing: the object back at its own x, the run over
            auto it = g_blurb_runs.find(blurb);
            if (it != g_blurb_runs.end()) {
                blurb_clip_back(it->second);
                const u32 o = pc_call(0x143d50, LW(blurb), LW(blurb + 4), 1);
                if (o) native_hud_whole(o, 0, 0, 0, 0);            // not running: drawn as the game has it
                if (o && o == it->second.obj && LW(blurb + 412) == 1 && fl(o + 48) != it->second.home) set_fl(o + 48, it->second.home), SB(o + 43, 4);
                g_blurb_runs.erase(it);
            }
        }
        return;
    }
    g_pc_ctx = &c;
    const u32 obj = pc_call(0x143d50, LW(blurb), LW(blurb + 4), 1);     // FindFlailerObject(screen, object, a text)
    const u32 font = obj ? pc_call(0x13fe18, LW(obj + 80)) : 0;         // FindFont(the object's font)
    if (!obj) return;
    const char *now = (const char *)host(blurb + 148);
    const size_t len = strnlen(now, 255);
    {   // At rest the object has the whole line, every frame (the slide in was printed cut, above): by the game's own SetString, as
        // Animate's FlailerPrintf ends, only when the object has not got it already (as many letters as it holds, +84 less its NUL)
        const u32 most = LW(obj + 84);
        const size_t want = most ? std::min<size_t>(len, most - 1) : len;
        const char *has = (const char *)host(obj + 100);
        if (strncmp(has, now, want) != 0 || has[want] != 0) pc_call(fn::SetString, obj, blurb + 148);
    }
    if (!font) return;
    native_hud_whole(obj, 0, 0, 0, 0);         // not running unless it is found to run below (then said again with its way)
    BlurbRun &r = g_blurb_runs[blurb];
    if (r.line.size() != len || memcmp(r.line.data(), now, len) || r.obj != obj) {
        blurb_clip_back(r);
        r = BlurbRun();
        r.line.assign(now, len);
        r.since = menu_seconds();
        r.obj = obj;
        const u64 key = (u64)obj << 32 | (u32)(LW(blurb + 4) ^ LW(blurb) * 31u);
        auto home = g_blurb_home.find(key);
        if (home == g_blurb_home.end()) {
            if (g_blurb_home.size() > 256) g_blurb_home.clear();
            home = g_blurb_home.emplace(key, fl(obj + 48)).first;
        }
        r.home = home->second;
        if (fl(obj + 48) != r.home) set_fl(obj + 48, r.home), SB(obj + 43, 4);      // (left moved by a run its screen closed on)
    }
    const float scale = fl(obj + 56), room = 640.0f - 14.0f - r.home;
    if (len < 2 || !(scale > 0) || !(room > 40)) return;
    if (fl(obj + 48) != r.home) set_fl(obj + 48, r.home), SB(obj + 43, 4);         // the object stays; the renderer moves the line
    italic_fonts_narrow();
    const size_t most = LW(obj + 84) ? std::min<size_t>(len, LW(obj + 84)) : len;      // (no more letters than the object holds)
    const float total = text_width(font, r.line.data(), most, scale);
    if (total <= room) return;              // it fits: as the game has it
    const int w43 = native_vk_width43();
    if (w43 <= 0) return;                   // (the renderer not made yet)
    if (LW(obj + 88) & 0x10u) {             // the game's own clip off while it runs (blurb_clip_back)
        SW(obj + 88, LW(obj + 88) & ~0x10u);
        SB(obj + 43, 4);
        r.unclipped = true;
    }
    // In pixels of the picture: the menus' 640 are its 4:3 middle. The step is the whole number of them nearest to 45 a second of
    // the menus' units, at least one, a step a call (Animate runs once a frame; by the clock a frame a little early or late made 0
    // or 2 steps: "it moves with a shake"). The way ends on a whole pixel too.
    const float px = 640.0f / (float)w43;
    const int step = std::max(1, (int)std::lround(45.0f / 60.0f / px));
    const float way = std::ceil((total - room) / px);
    const double t = menu_seconds();
    float gone = 0;
    if (r.phase == 0 && t - r.since > 3.0) r.phase = 1, r.since = t, r.frames = 0;
    if (r.phase == 1) {
        gone = (float)(++r.frames * step);
        if (gone >= way) gone = way, r.phase = 2, r.since = t;
    } else if (r.phase == 2) {
        gone = way;
        if (t - r.since > 2.0) r.phase = 0, r.since = t, gone = 0;
    }
    // how far it went since the frame before (put back to its start, or a new line, is no way), how far it is in all, its place
    native_hud_whole(obj, gone > r.last_gone ? gone - r.last_gone : 0.0f, gone, room / px, r.home);
    r.last_gone = gone;
}

// ---- a row's label too long for its place: cut there, and running while it has the highlight ----------------------------------
// The user, 2026-12-08, of the Russian disc's Extras ("Без вступительных роликов" over the value's left arrow): a label longer than
// its place is cut at it while the row is not highlighted, and runs only while it is. The place ends where the user put it: after
// the "к" of "роликов" on his picture, 382 of the menus' 640 (the value's left arrow stands at 389, the labels start at 153).
// The rows are the Options screen's MENUITEM_1..7 on a port's page (those have the values and their arrows); the cut and the run are the help line's
// (native_hud_whole: the renderer moves the whole line by whole pixels and cuts it to its place), and so is the way it runs: three
// seconds at its start, on to its end at the same pace, two seconds there, again. A row that gets or loses the highlight starts
// over from its first letter. The game's pulse of the highlighted row (ANIMATING_MENUITEM, a copy of its whole text that swells)
// stays, cut at the same edge and moved as far as the row's text (the user, 2026-12-08: "keep the highlight's animation but cut it
// at the letters' edge"; it was held off the first time). Both are cut by the 640's window, not from their first letter: the
// pulse's first letter is not where the row's is. The row's window starts a little left of its own x; the pulse's has no left
// edge while the row stands at its start (it swells to both sides), and the row's once the row has moved.
static const float kRowLabelEnd = 382.0f;
struct RowRun {
    std::string text;
    bool lit = false;
    double since = 0;
    int phase = 0, frames = 0;
    float last_gone = 0;
    bool unclipped = false;
};
static std::map<u32, RowRun> g_row_runs;    // by the label's object
static void row_run_end(u32 obj, RowRun &r)
{
    if (r.unclipped) {
        SW(obj + 88, LW(obj + 88) | 0x10u);
        SB(obj + 43, 4);
        r.unclipped = false;
    }
    native_hud_whole(obj, 0, 0, 0, 0);
}
static int highlighted_slot();
static void row_runs_frame()
{
    const u32 live = LW(gp() - 16888), hash = live ? LW(live) : 0;
    PcPage *pg = hash ? page_by_hash(hash) : nullptr;
    const u32 project = find_project(FRONTB_PROJECT);
    const u32 s = project && pg ? find_screen(project, hash) : 0;     // (Options' own rows have no values beside them)
    static u32 last_screen;
    if (s != last_screen) {                 // another screen: the last one's rows as the game has them
        for (auto &[o, r] : g_row_runs) row_run_end(o, r);
        g_row_runs.clear();
        last_screen = s;
    }
    const int w43 = native_vk_width43();
    if (!s || w43 <= 0) return;
    italic_fonts_narrow();
    const int lit_slot = pc_asking() ? 0 : highlighted_slot();
    const float px = 640.0f / (float)w43;
    const int step = std::max(1, (int)std::lround(45.0f / 60.0f / px));
    const double t = menu_seconds();
    const u32 pulse = live ? find_object(s, ANIMATING_MENUITEM, 1) : 0;
    bool pulse_told = false;
    for (int k = 1; k <= 7; k++) {
        const u32 obj = find_object(s, menuitem_hash(k), 1);
        if (!obj) continue;
        auto it = g_row_runs.find(obj);
        const u32 font = pc_call(0x13fe18, LW(obj + 80));
        const float scale = fl(obj + 56), home = fl(obj + 48), room = kRowLabelEnd - home;
        const char *text = (const char *)host(obj + 100);
        const size_t len = strnlen(text, LW(obj + 84) ? std::min<u32>(LW(obj + 84), 255) : 255);
        const bool lit = k == lit_slot;
        if (!LB(obj + 41) || !font || !(scale > 0) || !(room > 40) || len < 2 || text_width(font, text, len, scale) <= room) {
            if (it != g_row_runs.end()) row_run_end(obj, it->second), g_row_runs.erase(it);
            continue;
        }
        RowRun &r = g_row_runs[obj];
        if (r.text.size() != len || memcmp(r.text.data(), text, len) || r.lit != lit) {
            r.text.assign(text, len);
            r.lit = lit;
            r.since = t, r.phase = 0, r.frames = 0, r.last_gone = 0;
        }
        if (LW(obj + 88) & 0x10u) {         // the game's own clip off: the renderer cuts it (as the help line's)
            SW(obj + 88, LW(obj + 88) & ~0x10u);
            SB(obj + 43, 4);
            r.unclipped = true;
        }
        float gone = 0;
        if (lit) {
            const float way = std::ceil((text_width(font, text, len, scale) - room) / px);
            if (r.phase == 0 && t - r.since > 3.0) r.phase = 1, r.since = t, r.frames = 0;
            if (r.phase == 1) {
                gone = (float)(++r.frames * step);
                if (gone >= way) gone = way, r.phase = 2, r.since = t;
            } else if (r.phase == 2) {
                gone = way;
                if (t - r.since > 2.0) r.phase = 0, r.since = t, gone = 0;
            }
        }
        const float moved = gone > r.last_gone ? gone - r.last_gone : 0.0f;
        native_hud_whole(obj, moved, gone, room / px, home, home - 2.0f, kRowLabelEnd);
        if (lit && pulse) {
            native_hud_whole(pulse, moved, gone, room / px, home, gone > 0 ? home - 2.0f : -640.0f, kRowLabelEnd);
            pulse_told = true;
        }
        r.last_gone = gone;
    }
    if (pulse && !pulse_told) native_hud_whole(pulse, 0, 0, 0, 0);       // a row that fits: its pulse as the game has it
}

// ---- Zone Slow Motion: a second press ends it --------------------------------------------------------------------------
// The slow motion is the third of the player's zones: Player::RacingJoyHandler (0x178978: player, port, event, value) answers
// JOY_EVENT_ZONE_SLOMO (97, which only the port's keyboard has a key for) with RequestZone(player, 3, 1, 1, 1), which, granted,
// sets the world's time scale for a while (World::SetTimeScale) and Player +88 to 3; when the while is over the world calls
// ClearZone (0x178358: the blur off, World::ResetTimeScale, +88 to 0, the zone's sound stopped). Pressed again meanwhile the game
// asks for the zone anew (and mostly refuses: the zones' own waits).
// The user, 2026-11-24: "can the slow motion be turned off by pressing the key again?" So a press that comes while the player's
// zone is the slow motion ends it the game's own way (PlayerClearZone, 0x177c80) and asks for nothing. It is done here, on the
// event as the handler gets it, and not where the key is read: the event is what a replay keeps, so a replay ends it at the
// same place.
void HOOK_RacingJoyHandler(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 player = c.r[4].w[0], event = c.r[6].w[0], value = c.r[7].w[0] & 0xff;
    if (event == 97 && value && player && LW(player + 88) == 3) {
        static int told;
        if (told < 8) told++, fprintf(stderr, "zone: the slow motion is ended by its key\n");
        pc_call(0x177c80, player);
        return;
    }
    orig(c);
}

// ---- the Debug menu's Environment row: the wipers ---------------------------------------------------------------------
// The row was the storm's kind: PauseDebugMenu::OnMenuItemScroll (0x174364) steps it (SetStormType(GetStormType() - 1), 0 to 2),
// prints "Environment: %s" with GetStormTypeString's word, and gives every car of the world its "wipers always" word, Car +2116,
// from GetStormType() != 0 (CarRenderInfo::Render draws the two wiper models moving while it is set, or between the times at
// +2108 and +2112 that water under a wheel sets: Car::TurnWipersOnForDuration, 0x133528). The storm itself is not in the retail
// game: SetStormType (0x1703c0) is an empty function, GetStormType (0x1703c8) answers 1 always, the word is "<default>". So any
// step of the row turned every car's wipers on for good, with no way to turn them off but another race (the user, 2026-11-24:
// "there is a way to turn the wipers on, but then they do not go off").
// Here the row is the switch it was to be (the user: "yes, do it"): a step turns the wipers of every car on, the next one off;
// the three functions answer by what the cars have, and the row says which.
static bool wipers_always()
{
    const u32 world = g_pc_ctx ? LW(gp() - 22120) : 0;
    const u32 car = world ? LW(world) : 0;
    return car && car != world && LW(car + 2116) != 0;
}

void HOOK_SetStormType(Ctx &c, void (*orig)(Ctx &))
{
    (void)orig;
    g_pc_ctx = &c;
    const u32 on = wipers_always() ? 0 : 1;
    const u32 world = LW(gp() - 22120);
    int n = 0;
    for (u32 car = world ? LW(world) : 0; car && car != world && n < 64; car = LW(car), n++) SW(car + 2116, on);
    fprintf(stderr, "debug menu: the wipers of %d cars are %s\n", n, on ? "on" : "off");
}

void HOOK_GetStormType(Ctx &c, void (*orig)(Ctx &))
{
    (void)orig;
    g_pc_ctx = &c;
    c.r[2].d[0] = wipers_always() ? 1 : 0;
}

void HOOK_GetStormTypeString(Ctx &c, void (*orig)(Ctx &))
{
    (void)orig;
    g_pc_ctx = &c;
    static u32 on, off;
    if (!on) on = gstr_keep("Wipers On"), off = gstr_keep("Wipers Off");
    c.r[2].d[0] = (s64)(s32)(wipers_always() ? on : off);
}

// The developers' Debug menu (Extras' DEBUG.not.pretty) is always left with Esc (the user, 2026-11-18; a tester, 0.14: "ESCAPE
// doesn't back out"). Its own way back is MENU_BACK: PauseDebugMenu::MenuCallback (0x1740c0) answers message 17 with
// ChangeToScreen("Pause Menu", 0). Esc used to press Start with Triangle there, and the menus take one press a frame
// (FlailerScreenList::JoyHandler, 0x16cab0), so Start, a Select of the row, took Back's place; now Esc is Triangle alone on that
// screen (window_pad). And if the screen is still up eight frames after Esc went down (a popup, the help, a filtered port: what
// keeps MENU_BACK from a screen), the same change of screen is made here.
static void debug_menu_esc_frame()
{
    static bool held;
    static int wait = -1;
    const bool esc = window_key_down(0x1B);
    if (!pc_debug_menu()) {
        wait = -1;
        held = esc;
        return;
    }
    if (esc && !held) wait = 8;
    held = esc;
    if (wait > 0 && --wait == 0) {
        wait = -1;
        fprintf(stderr, "menus: Esc did not take the Debug menu back by itself: the pause menu is opened\n");
        pc_call(fn::ChangeToScreen, gstr("Pause Menu"), 0);
    }
}

static int g_main_row;                  // the main menu's highlighted row, from 0
int pc_main_menu_row() { return g_main_row; }
// The rows that the game's OnHighlight and Select do not know: the third is not its own any more, the fourth is what the third was (add_exit_row)
struct MainMenuRow {
    int number;
    const char *help;                           // nullptr: the game's, for Options
    void (*chosen)();
};
static const MainMenuRow kMainMenuRows[] = {{3, "Race other players on your own network, up to 8 in a race.", lan_menu_open}, {4, nullptr, nullptr}, {5, "Close the game.", pc_ask_exit}};
// Back does nothing on the PS2's main menu; here it asks as Quit Game does (issue 133, the user, 2026-12-31). Triangle is in 35 of the 77 cheat
// codes typed on this screen: they are heard under the question as well (EasterEggs has handlers of its own), and none has Cross.
void HOOK_HandleEvent__11NewMainMenu13ScreenMessageP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    enum { SELECT = 1, HIGHLIGHT = 4, BACK = 17, ANSWER = 21 };
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0], msg = c.r[5].w[0], data = c.r[6].w[0];
    pc_profile_loaded();
    if (msg == ANSWER && g_asking) return ask_answer(data);
    if (msg == BACK) {
        SW(data + 8, 0);                    // the screen stays
        return pc_ask_exit();
    }
    const u32 item = msg == SELECT || msg == HIGHLIGHT ? LW(data) : 0;
    const int number = item ? menuitem_slot(item) : -1;
    if (msg == HIGHLIGHT && number >= 1 && number <= 5) g_main_row = number - 1;
    const auto row = std::find_if(std::begin(kMainMenuRows), std::end(kMainMenuRows), [number](const MainMenuRow &r) { return r.number == number; });
    if (row == std::end(kMainMenuRows)) return orig(c);
    if (msg == HIGHLIGHT) {
        pc_call(fn::SetHighlightItem, self + 424, item);
        pc_call(fn::MainMenuHighlight, self, mi_mask_hash(number), 10009);       // (with Options' help line)
        if (row->help) blurb_text(self + 4, row->help);
    } else if (row->chosen) {
        row->chosen();
    } else {
        SW(data, menuitem_hash(3));
        orig(c);
        SW(data, item);
    }
}

// ---- the mouse in the menus ------------------------------------------------------------
// Pointing moves the selection, a left click is Enter, anywhere on a screen without rows; the right button does nothing, as in the PC NFS games.
// It goes through the pad, a press at a time, so that the game's own code selects, sounds and skips what is greyed out.
bool window_mouse(float &x, float &y, bool &left);
int window_wheel();
void window_wheel_forget();

// The pointer's presses, by the port of the player whose they are (the user, 2026-12-11: "the mouse must work for each player on
// their own"). The menus hear every event from a pad's port, and the keyboard's and the mouse's are sent as that port's
// (window_pad / window_pad2 -> pcactions.cpp): the pointer is player 1's on every screen with one player, and on the two players'
// car select whose half or window it hits (each half's Next and Back, each player's transmission window).
static int g_mouse_out[2], g_mouse_wait;

// (and the car's view of the car select: the directions a finger holds, window_finger_hold)
int pc_mouse_buttons(int port)
{
    if (pause_of_player2()) return port & 1 ? g_mouse_out[0] | g_mouse_out[1] : 0;       // player 2's pause hears their port alone
    return g_mouse_out[port & 1] | (port & 1 ? 0 : window_finger_hold());
}

// What a finger's gestures are on the screen that is up (window_finger_gesture): the car select (IsCarSelectScreenActive, 0x198418:
// SelectCarScreen::pSelectCarScreen at gp - 19968; its first CarSelector at +4) is 1, and 2 while that selector is going to the view
// of the car (DesiredSelectorMode +0x64 is SELECTOR_MODE_ORBIT +0x5c; CarSelector::EnterOrbitMode); the menus are 0.
// The track select (0x15417b53) and the event tree (0x147f8a59) are 1 as well: a swipe is one press, across the track or the
// event, up and down the time of day or the event (the user, 2026-12-16: "a vertical swipe on the tracks does not change the
// track's weather"; Up / Down there are the time of day, SelectTrackScreen::ScreenCallback 0x1a0230, messages 8 / 9).
static const u32 TRACK_SELECT_SCREEN = 0x15417b53, EVENT_TREE_SCREEN = 0x147f8a59;
static int finger_gesture_now()
{
    const u32 up = pc_screen_hash();
    if (up == TRACK_SELECT_SCREEN || up == EVENT_TREE_SCREEN) return 1;
    const u32 scr = LW(gp() - 19968);
    if (!scr || !LW(scr)) return 0;
    const u32 cs = LW(scr + 4);
    if (!cs) return 0;
    return fl(cs + 0x64) == fl(cs + 0x5c) && fl(cs + 0x5c) != fl(cs + 0x58) ? 2 : 1;
}

// a click: the button pressed for that port, and released a few frames on (the game takes the edge)
static bool mouse_press(int button, int port = 0)
{
    if (g_mouse_wait > 0) return false;
    g_mouse_out[port & 1] = 1 << button;
    g_mouse_wait = 4;
    return true;
}

bool pc_tap(int button) { return mouse_press(button); }

// The help of a screen is up: the game's panel that slides in over it, FlailerScreenList +0x1c4, on screen while its X is under 640
// (the test of 0x1e4170). It hears only the button that opened it, Circle (the Help hint's): Esc there is that button (window_pad).
bool pc_help_up()
{
    if (!g_pc_ctx) return false;
    if (const u32 list = LW(gp() - 21324))
        if (const u32 panel = LW(list + 0x1c4))
            if (const u32 mover = LW(panel + 0x14)) return fl(mover + 8) < 640.0f;
    return false;
}

// Whose button opened the help that is up (pc_paint_buttons paints the buttons' font with that player's device while it is):
// the port of the menus' last press as it came up
int pc_help_player()
{
    static bool was;
    static int whose;
    const bool up = pc_help_up();
    if (up && !was) whose = g_press_port;
    was = up;
    return up ? whose : 0;
}

// the object of a menu item: by the screen's hash, in whichever project has it
static u32 find_menu_screen(u32 hash)
{
    u32 list = gp() - 22424;
    for (u32 p = LW(list); p && p != list; p = LW(p))
        if (u32 s = find_screen(p, hash)) return s;
    return 0;
}

// A hint's place across (Help, Back, the port's Delete and Edit; and a row's, an arrow's), in the pointer's numbers: the 4:3 block's 512, as window_mouse
// gives them. On a wide picture a hint by an edge (wide_menu_parts, carsel_parts: part 0 the left, 1 the right) is drawn away from
// its 4:3 place, at x f + part 512 (1 - f) of the wide screen's 512 (native.cpp, unstretch_2d); in the block's numbers that is
// (part 512 - 256)(1 - f) / f further on. Its letters keep their 4:3 size, so the zones round it keep theirs. (Issue 44, the user,
// 2026-12-01: "the mouse reads the touch zone of Help and Del wrong": the zones stood where the hints are on 4:3.)
// how far a hint's zone reaches past its word's left end, in the pointer's numbers: the word's width (0.8 of the 640's), or the
// zone's old reach where the word is shorter (hints_follow keeps the next hint's zone clear of it)
static float hint_reach(u32 word, float least)
{
    const int w = (int)pc_call(fn::ObjectWidth, word);
    return std::max(least, w > 0 && w < 640 ? (float)w * 0.8f + 4.0f : 0.0f);
}

// Where the last frame drew it, as the renderer says (native_drawn_shift: whatever moved it, an edge, a window's fraction, the lines;
// the user, 2026-12-11, issue 67: wider than 16:9 the zones missed the buttons); not drawn there, by its part as above.
static float drawn_x(u32 o)
{
    float x = fl(o + 48) * 0.8f;
    const float f = native_narrow();
    if (!native_frame_wide() || f >= 1.0f) return x;
    float dx;
    if (native_drawn_shift(o, dx)) return x + dx;
    const float part = native_menu_part_of(o);
    if (part >= 0.0f && part <= 1.0f) x += (part * 512.0f - 256.0f) * (1.0f - f) / f;
    return x;
}

// The two players' car select's Next and Back of each half (add_carsel2p_hints) under the pointer: either player's, its word with
// its icon to the left of it as Back's, lit as Back's is; 1, 2 player 1's Next, Back, 3, 4 player 2's, 0 none. They answer the
// pointer with the players' windows up as well (the transmission's, the handling's, Ready: the popups in mouse_frame), Next being
// Cross there, the window's choice, and Back Triangle, a step back; so neither player waits on the other's window.
static int c2p_hints_mouse(bool inside, float x, float y)
{
    int on_c2p = 0;
    if (!pc_carsel2p_hints()) return 0;
    for (int p = 0; p < 2; p++) {
        const u32 s = find_menu_screen(kCarsel2P[p]);
        for (int k = 0; k < 2 && s; k++) {
            const u32 w = find_object(s, c2p_hash(p, k * 2 + 1), 1);
            if (!w || (s8)LB(w + 41) != 1) continue;
            const float wx = drawn_x(w), wy = fl(w + 52) * (448.0f / 480.0f);
            const bool on = !on_c2p && inside && x >= wx - 30 && x < wx + hint_reach(w, 40) && y >= wy - 8 && y < wy + 20;
            if (on) on_c2p = p * 2 + k + 1;
            const u32 color = on ? 0x80004080u : 0x80808080u;
            if (LW(w + 92) != color) SW(w + 92, color), SB(w + 43, 7);
        }
    }
    return on_c2p;
}
static void c2p_hint_press(int on_c2p) { mouse_press(on_c2p % 2 ? PCB_CROSS : PCB_TRIANGLE, on_c2p <= 2 ? 0 : 1); }

// Whether the pointer is on a window with no buttons (the two players' Ready, 49070: X or Start goes on, Triangle back), by its
// texts as they stand: a text is centred on its place as a button's is (its width, at least 40 each way), its line 30 high
static bool on_window(u32 pchunk, bool inside, float x, float y)
{
    if (!pchunk || !inside) return false;
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (u32 o = LW(pchunk + 32); o && o != pchunk + 32; o = LW(o)) {
        if ((s8)LB(o + 41) != 1) continue;
        const float ox = drawn_x(o), oy = fl(o + 52) * (448.0f / 480.0f);
        float half = 0;
        if ((s8)LB(o + 40) == 1) {
            const int w = (int)pc_call(fn::ObjectWidth, o);
            half = std::max(40.0f, w > 0 && w < 640 ? (float)w * 0.4f : 0.0f);
        }
        x0 = std::min(x0, ox - half), x1 = std::max(x1, ox + half);
        y0 = std::min(y0, oy), y1 = std::max(y1, oy + 30.0f);
    }
    return x0 <= x1 && x >= x0 - 12 && x <= x1 + 12 && y >= y0 - 12 && y <= y1 + 12;
}

// The game's arrows under a finger (Android; the user, 2026-12-16: "the arrows on the selectors do not work from a finger"). The
// mouse has the row's LEFT_ARROW and RIGHT_ARROW alone, the first of each a screen has, in a zone of 40 x 32; a finger missed it
// and the tap was the row's Select (a step on, whichever arrow was meant), and the selectors' arrows had none: the car select's
// strip (LEFT_ARROW_SELECT, RIGHT_ARROW_SELECT) and colours (UP_ARROW, DOWN_ARROW), the track select's strip and time of day, its
// lap window (LAP_LEFT_ARROW, LAP_RIGHT_ARROW), the jukebox's rows (LEFT_ARROW1..5), the Controller screen's (LEFT_ARROW_1, _2,
// the port's copies). Here every arrow shown on the screens up is a button by its name, its zone its picture's box
// (GetWidth 0x140588, GetHeight 0x1405e0, Flailer's 640 x 480 in the 512 x 448) grown to a finger's: a row's arrow by half a row
// up and down (the rows above and below are their own), any other by 26 all round. The nearest one's middle wins. The two
// players' car select's lower half (0x18dc8e53) is player 2's. The lap window's arrows only while the lap window is up
// (SelectTrackScreen, gp-19760, +0 is 0: StartLapSelector 0x1a04f8), the track select's others only while it is not.
struct FingerArrow {
    int button = -1, port = 0;
    bool row = false;           // a row's value arrow (the menu's Left / Right of the highlighted row)
    bool fixed = false;         // a row's that stays by its row (the Controller screen's LEFT_ARROW_1, _2, _D1, _D2), not the highlight's
    u32 screen = 0;             // whose
};
static bool finger_arrow_at(float x, float y, FingerArrow &out)
{
    // The mouse too, since 2026-12-24, for the arrows that are no menu row's (mouse_frame's arrow_at): it points better than a finger.
    const float around = window_finger() ? 26.0f : 10.0f;
    const u32 track = LW(gp() - 19760);
    const bool laps = track && LW(track) == 0;
    float best = 1e9f;
    for (u32 hash : visible_screens()) {
        const u32 s = find_menu_screen(hash);
        if (!s) continue;
        for (u32 o = LW(s + 32); o && o != s + 32; o = LW(o)) {
            if ((s8)LB(o + 40) != 2 || (s8)LB(o + 41) != 1) continue;
            char nm[25] = {};
            for (int i = 0; i < 24; i++) nm[i] = (char)LB(o + 16 + i);
            const std::string name(nm);
            if (name.find("ARROW") == std::string::npos) continue;
            const bool lap = name.rfind("LAP_", 0) == 0;
            const std::string n = lap ? name.substr(4) : name;
            int button = -1;
            if (n.rfind("LEFT_ARROW", 0) == 0) button = PCB_LEFT;
            else if (n.rfind("RIGHT_ARROW", 0) == 0) button = PCB_RIGHT;
            else if (n == "UP_ARROW") button = PCB_UP;
            else if (n == "DOWN_ARROW") button = PCB_DOWN;
            if (button < 0) continue;
            if (hash == TRACK_SELECT_SCREEN && lap != laps) continue;
            const bool row = !lap && (button == PCB_LEFT || button == PCB_RIGHT) && n.find("_SELECT") == std::string::npos;
            const int w = (int)pc_call(fn::ObjectWidth, o), h = (int)pc_call(0x1405e0, o);
            const float bw = (w > 0 && w < 200 ? (float)w : 16.0f) * 0.8f, bh = (h > 0 && h < 200 ? (float)h : 16.0f) * (448.0f / 480.0f);
            const float cx = drawn_x(o) + bw * 0.5f, cy = fl(o + 52) * (448.0f / 480.0f) + bh * 0.5f;
            const float rx = bw * 0.5f + (row ? std::min(18.0f, around) : around), ry = row ? 16.0f : bh * 0.5f + around;
            const float dx = std::fabs(x - cx), dy = std::fabs(y - cy);
            if (dx > rx || dy > ry) continue;
            const float d = dx * dx + dy * dy;
            if (d >= best) continue;
            best = d;
            out.button = button, out.row = row, out.screen = hash;
            out.fixed = row && n.size() > 11 && n[n.find("ARROW") + 5] == '_';
            out.port = hash == 0x18dc8e53u ? 1 : 0;
        }
    }
    return out.button >= 0;
}

// A finger's tap on a row of the jukebox's list (Android): the choice goes there, the pad's Up and Down as many times as it takes
// (jukebox.cpp, pc_jukebox_row_step: its own list, no menu's rows, so the pointer had only the genre), and its tune plays as after
// a step. The genre's row, tapped from the list, is the list left upwards. A row is its artist's line and its title's.
unsigned pc_jukebox_row_key(int kind, int slot);
int pc_jukebox_row_step(int slot);
static bool jukebox_tap(u32 chunk, u32 menu, float x, float y, int hovered)
{
    int slot = -2;
    for (int k = 0; k < 5 && slot == -2; k++) {
        const u32 t = find_object(chunk, pc_jukebox_row_key(0, k), 1), a = find_object(chunk, pc_jukebox_row_key(1, k), 1);
        if (!t || !a || (s8)LB(t + 41) != 1) continue;
        const float y0 = std::min(fl(t + 52), fl(a + 52)) * (448.0f / 480.0f), y1 = std::max(fl(t + 52), fl(a + 52)) * (448.0f / 480.0f) + 18.0f;
        if (y >= y0 - 3.0f && y < y1 && x >= drawn_x(a) - 20.0f) slot = k;
    }
    if (slot == -2 && hovered == 0) slot = -1;
    if (slot == -2) return false;
    int steps = 0;
    for (int st; steps < 12 && (st = pc_jukebox_row_step(slot)) != 0; steps++) pc_call(0x16a458, menu, 0, st > 0 ? 4 : 3, 1);
    return slot >= 0 || steps > 0;
}

// The letter grid under a finger (Android): the game's keyboard of the name the profiles' New Profile types (pc_name_grid) or the
// Player Names screen's (NameEntry's own, g_ne_kb). A tap on a letter puts the grid's cursor there and is its Select, as a gamepad's
// Cross on it: the letter typed, '(' the one before deleted, ')' the name taken. The letters are the screen's objects CHAR_<row><column>
// (tKeyboard::RedrawCharSet), each found by its centre (FlailerGetCenterX/Y, tKeyboard::GetColumnX/GetRowY), Flailer's 640 x 480.
static u32 g_ne_kb;
static std::chrono::steady_clock::time_point g_ne_kb_at;
static u32 tap_keyboard()
{
    if (pc_name_grid_mode() == 2) return g_grid_kb;
    if (g_ne_kb && std::chrono::steady_clock::now() - g_ne_kb_at < std::chrono::milliseconds(200)) return g_ne_kb;
    return 0;
}

static bool grid_tap(u32 kb, float x, float y)
{
    const u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, LW(kb)) : 0;
    if (!s) return false;
    const int rows = std::min<int>((int)LW(kb + 8), 16), cols = std::min<int>((int)LW(kb + 12), 16);
    int best_r = -1, best_c = -1;
    float best = 1e9f;
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            char name[16];
            snprintf(name, sizeof name, "CHAR_%X%X", r, c);
            const u32 h = pc_hash(name), o = find_object(s, h);
            if (!o || (s8)LB(o + 41) != 1) continue;
            const float cx = (float)(s32)pc_call(0x144888, LW(kb), h), cy = (float)(s32)pc_call(0x144860, LW(kb), h);
            const float lx = drawn_x(o) + (cx - fl(o + 48)) * 0.8f, ly = cy * (448.0f / 480.0f);
            const float d = (x - lx) * (x - lx) + (y - ly) * (y - ly);
            if (d < best) best = d, best_r = r, best_c = c;
        }
    if (best_r < 0 || best > 22.0f * 22.0f) return false;      // not on a letter: the hints and the rest are the pointer's as before
    SW(kb + 0x10, (u32)best_r);                     // tKeyboard::CurrentRow, CurrentColumn
    SW(kb + 0x14, (u32)best_c);
    pc_call(0x24c948, kb);                          // tKeyboard::UpdateCursor: the cursor goes to it
    mouse_press(PCB_CROSS);                         // its Select (the screen's message 1), as the gamepad's
    return true;
}

static void mouse_frame()
{
    static float last_x = -1, last_y = -1;
    static bool last_left;
    static int pending = -1, tries;
    static bool click;
    float x = 0, y = 0;
    bool left = false;
    bool inside = window_mouse(x, y, left);
    bool pressed = left && !last_left;
    last_left = left;
    native_icon_colour(0, 0);               // (a results hint under the pointer says so again below)
    if (g_mouse_wait > 0) {                 // a press, then a release: the game takes the edge
        if (--g_mouse_wait <= 2) g_mouse_out[0] = g_mouse_out[1] = 0;
    }
    const int gesture = window_finger() ? finger_gesture_now() : 0;
    window_finger_gesture(gesture);
#ifdef HP2_DEBUGCAM
    if (pc_photo_on()) {                    // Photo Mode: the pointer is its own (photomode.cpp: the hints, turning, the wheel)
        pending = -1, click = false;
        return;
    }
#endif
    if (pressed && inside)
        if (const u32 kb = tap_keyboard())
            if (grid_tap(kb, x, y)) {
                pending = -1, click = false;
                return;
            }
    // A replay's bar of buttons (ReplayScreen draws it itself, REPLAYBOTTOM_NEW: no Flailer rows). Each symbol with the key under it is
    // a button for the pointer: a click is that button's press, and held on the two that wind the replay it stays pressed. The places
    // are the bar's own (pcplatform.cpp, kBarKeys: texels of a picture 640 wide, shown 0.8 of that in the 512), the rows as measured.
    if (pc_replay_playing() && !menu_on_screen()) {
        static const struct { float x; int button; bool hold; } kKeys[] = {
            {60.4f, PCB_LEFT, true}, {95.2f, PCB_SQUARE, false}, {132.0f, PCB_CROSS, false}, {166.8f, PCB_TRIANGLE, false},
            {202.4f, PCB_CIRCLE, false}, {236.0f, PCB_RIGHT, true}, {271.6f, PCB_SELECT, false}, {308.8f, PCB_START, false}};
        pending = -1, click = false;
        // Its help (pc_help_up) hears only the button that opened it. A left click anywhere is that button.
        if (pc_help_up()) {
            if (pressed && inside) mouse_press(PCB_CIRCLE);      // the bar's "?"
            return;
        }
        if (inside && left && y >= 366 && y <= 426)
            for (const auto &k : kKeys)
                if (std::fabs(x - k.x) <= 15 && (pressed || (k.hold && g_mouse_out[0] == 1 << k.button))) {
                    g_mouse_out[0] = 1 << k.button;
                    g_mouse_wait = 4;
                }
        // a finger held on one of the two that wind it: pressed while it stays (a finger's click is only its lift)
        float hx, hy;
        if (window_finger_held(hx, hy) && hy >= 366 && hy <= 426)
            for (const auto &k : kKeys)
                if (k.hold && std::fabs(hx - k.x) <= 18) {
                    g_mouse_out[0] = 1 << k.button;
                    g_mouse_wait = 4;
                }
        return;
    }
    if (pc_car_input()) {
        window_wheel_forget();              // (turned while driving: not the pause menu's when it comes)
        pending = -1, click = false;
        return;
    }
    if (window_capturing()) {               // a key is waited for: the pointer moves nothing under it
        window_wheel_forget();
        pending = -1, click = false;
        return;
    }
    bool moved = inside && (x != last_x || y != last_y);
    if (inside) last_x = x, last_y = y;

    // A question over the screen (quit the race, restart it, and the like): a tPopupMenu, FlailerScreenList +392, with two or three buttons
    // side by side that are no menu's rows. The pointer on a button highlights it the popup's own way, a click on one is Cross on it; a click
    // beside them does nothing. bIsActive +0, Config.nButtons +4, Config.PopupScreenHash +16, MenuItems +76, CurrentMenuIndex +92.
    // Both of the two players' car select's windows can be up at once (the transmission's, "Select Car Dialog P1" 0x6344da01 and
    // "... P2" 0x6344da02): each is its player's, the pointer works whichever it is over, and a click is Cross from that player's
    // port. Any other is player 1's. (It took the first window up and pressed player 1's Cross: on player 2's window that chose
    // player 1's car, and player 1's window came up. The user, 2026-12-11.)
    if (u32 lists = LW(gp() - 21324)) {
        bool any = false;
        for (int k = 0; k < 2; k++) {
            const u32 pop = LW(lists + 392 + 4 * k);
            if (!pop || !LB(pop)) continue;
            any = true;
            const u32 pchunk = find_menu_screen(LW(pop + 16));
            const int buttons = std::min<int>((int)LW(pop + 4), 3);
            int over = -1, shown = 0;
            for (int b = 0; b < buttons && pchunk; b++) {
                const u32 item = LW(pop + 76 + 4 * b);
                u32 o = item ? find_object(pchunk, LW(item + 12)) : 0;
                if (!o) o = find_object(pchunk, 0xe0105663u + (u32)b);      // POPUP_1, POPUP_2, POPUP_3
                if (!o || (s8)LB(o + 41) != 1) continue;
                shown++;
                // a button's text is centred on its place: Flailer's 640 x 480 in the 512 x 448, as below (across: where it was drawn)
                const float bx = drawn_x(o), by = fl(o + 52) * (448.0f / 480.0f) + 15.0f;
                if (inside && std::fabs(x - bx) < 80 && std::fabs(y - by) < 24) over = b;
            }
            if (over >= 0 && (moved || pressed) && (u32)over != LW(pop + 92)) {
                pc_call(0x16b5f0, pop);         // tPopupMenu::UnHighlightCurrentMenuItem
                SW(pop + 92, (u32)over);
                pc_call(0x16b618, pop);         // tPopupMenu::HighlightCurrentMenuItem
            }
            // (a window with no buttons, the two players' Ready: a click on it is Cross, its player's going on)
            const u32 ph = LW(pop + 16);
            const bool car_window = ph == 0x41c2fdc3u || ph == 0x6344da01u || ph == 0x6344da02u;     // (other messages keep their way)
            if (pressed && (over >= 0 || (!shown && car_window && on_window(pchunk, inside, x, y)))) {
                mouse_press(PCB_CROSS, LW(pop + 16) == 0x6344da02u ? 1 : 0);
                pressed = false;
            }
        }
        if (any) {
            pending = -1, click = false;
            // the two players' car select: each half's Next and Back go on working, whoever's window is up
            if (const int on = c2p_hints_mouse(inside, x, y); on && pressed) c2p_hint_press(on);
            return;
        }
    }

    // The title screen has no rows, only its line "PRESS ENTER": a click anywhere in the window is that press, Cross, as Enter is
    // (the user, 2026-11-25: "make it so that the mouse can press Press Enter on the title screen"). Not while it plays a film
    // (TitleScreen::pInstance gp-21156, State +12 == 2): no pointer shows then.
    if (pc_on_title()) {
        pending = -1, click = false;
        const u32 title = LW(gp() - 21156);
        // a finger's tap on a film is a button, as Enter or the gamepad's Cross: the film stops (a phone has no keys; a mouse's
        // click still does not, the user's choice for the PC)
        if (pressed && inside && (!(title && LW(title + 12) == 2) || window_finger())) mouse_press(PCB_CROSS);
        return;
    }

    // A race's objective before the start has no row and no hint, only "press X": a finger's tap anywhere is that press (Android;
    // a phone has no Enter, the user, 2026-12-16: "adapt every place of the menus to a finger")
    if (window_finger() && pressed && inside) {
        const std::string up = screen_name();
        if (up == "Pre Race Blurb" || up == "Pre Race 2P Be A Cop") {
            pending = -1, click = false;
            mouse_press(PCB_CROSS);
            return;
        }
    }

    u32 list = LW(gp() - 21324), node = list ? LW(list + 412) : 0;
    u32 screens = node ? node + 8 : 0, screen = screens ? LW(screens) : 0;
    u32 menu = screen && screen != screens ? LW(screen + 8) : 0;
    u32 chunk = menu ? find_menu_screen(LW(menu + 20)) : 0;
    int count = 0, current = -1, hovered = -1;
    if (chunk) {
        float best = 1e9f;
        static const bool diag = getenv("HP2_DIAG") != nullptr;
        static u32 diag_menu;
        if (diag && diag_menu != LW(menu + 20)) {
            diag_menu = LW(menu + 20);
            fprintf(stderr, "menu %08x: the items' states", LW(menu + 20));
            for (u32 item = LW(menu); item && item != menu; item = LW(item)) fprintf(stderr, " %x", LW(item + 8));
            fprintf(stderr, "\n");
        }
        for (u32 item = LW(menu); item && item != menu; item = LW(item), count++) {
            if (item == LW(menu + 8)) current = count;
            // A greyed item (View Replay in the first second of a race) is not the pointer's to pick: the game steps over it, the selection
            // never gets there and went back and forth instead. FlailerMenuItem::State +8, bit 0: the item can be chosen; GrayMenuItem
            // (0x16d198) clears it for "grey" and for "hidden" and sets it for "as usual".
            if (!(LW(item + 8) & 1)) continue;
            u32 o = find_object(chunk, LW(item + 12));
            if (!o || (s8)LB(o + 41) != 1) continue;
            if (list_row_far(menu, o)) continue;
            // Flailer's 640 x 480 in the 512 x 448, measured on the screens: the middle of a text's line
            float ix = drawn_x(o), iy = fl(o + 52) * (448.0f / 480.0f) + 15.0f;
            float d = y - iy;
            if (d < 0) d = -d;
            if (inside && x >= ix - 24 && d < 22 && d < best) best = d, hovered = count;
        }
    }
    // The pointer in the menus, directly (the user, 2026-11-23: "hit the items directly"). The highlight used to walk to the row
    // pointed at, a pad's Up or Down every four frames, and a click waited for it to arrive. Now the menu's own handler of those
    // events is called here, at once and as often as it takes: FlailerMenu::JoyHandler (0x16a458: menu, port, event, value) is
    // what FlailerScreenList::JoyHandler ends in for a pad's event. Event 3 / 4 (up / down) asks the screen (message 8 / 9, which
    // moves a list's mask and may refuse) and steps to the next row that can be chosen, with the sound; 9 (MENU_SELECT) is the
    // row's Select (message 1); 5 / 6 its Left / Right. So everything the game does for a press is done, only not through a pad.
    // Not while the help panel is up, nor on a screen that listens to the other pad alone (FlailerScreen +16, its filter port:
    // the mouse is the first player's, as its presses were). hp2.ini [keyboard] mouse_direct=0: the old way.
    bool direct = false;
    if (g_cfg.mouse_direct && menu && chunk && count) {
        const u32 filter = LW(screen + 16);
        direct = !pc_help_up() && (filter == 0xffffffffu || filter == 0);
    }
    const auto current_now = [&]() {
        int i = 0;
        for (u32 item = LW(menu); item && item != menu; item = LW(item), i++)
            if (item == LW(menu + 8)) return i;
        return -1;
    };
    // The highlight to a row, straight towards it, never round over an end of the menu (it steps over what cannot be chosen itself);
    // false: the menu would not go there. It went the shorter way round, by the rows that can be chosen, and a tie went down. A short
    // page goes round at neither end (page_event, 2026-11-28): on the profiles' first screen, a name and New Profile, from New Profile
    // up to the name both ways were one step, Down was taken and refused, and the highlight stood on New Profile, a click too (issue
    // 44, a tester, 2026-12-01: "it gets stuck and will not update for the actual profile, even if I try clicking"). Round over an
    // end, a long page's first or last slot scrolls the rows instead.
    const auto go = [&](int target) {
#ifdef HP2_DEBUGCAM
        // the pause menu with Photo Mode's row: its rows are not in the order of their numbers either (photo_row_layout)
        if (LW(menu + 20) == CONTROLLER_SCREEN || photo_pause_menu(menu)) {
#else
        if (LW(menu + 20) == CONTROLLER_SCREEN) {
#endif
            // the Controller screen's rows are not in the order of their numbers (Select Device, above): the row itself is set
            int i = 0;
            for (u32 item = LW(menu); item && item != menu; item = LW(item), i++)
                if (i == target) pc_call(0x16a3a8, menu, LW(item + 12));     // FlailerMenu::SetActiveMenuItem
            return current_now() == target;
        }
        for (int step = 0; step < count + 2; step++) {
            const int at = current_now();
            if (at < 0) return false;
            if (at == target) return true;
            pc_call(0x16a458, menu, 0, target > at ? 4 : 3, 1);
            if (current_now() == at) return false;      // refused: an edge that scrolls instead, a screen on its way out
        }
        return current_now() == target;
    };
    if (direct) {
        pending = -1, click = false;
        if (inside && (moved || pressed)) {
            // the screen hears of the activity as it does with every pad event (message 24: the attract demo's idle clock),
            // and so does the pads' own clock (GenerateJoyEvents: 0x2effe0 +12 = RealTimeNow, gp-19608)
            if (const u32 callback = LW(menu + 12)) {
                const u32 data = g_pc_ctx->r[29].w[0] - 0x40;      // room under the stack pointer that pc_call steps over
                SW(data, 0), SW(data + 4, 0), SW(data + 8, 0), SW(data + 12, 0);
                pc_call(callback, 24, data);
            }
            SW(0x2effe0 + 12, LW(gp() - 19608));
        }
        if (moved && hovered >= 0 && hovered != current) go(hovered);
    } else if (moved && hovered >= 0) {
        pending = hovered, tries = count + 2;
    }
    // the back button at the bottom: Flailer's 640 x 480 in the 512 x 448, as above
    bool on_back = false;
    if (u32 b = chunk ? find_object(chunk, back_text_hash(), 1) : 0)
        if ((s8)LB(b + 41) == 1) {
            const float bx = drawn_x(b), by = fl(b + 52) * (448.0f / 480.0f);
            on_back = inside && x >= bx - 30 && x < bx + hint_reach(b, 40) && y >= by - 8 && y < by + 20;     // (Delete's zone starts past it)
            const u32 color = on_back ? 0x80004080u : 0x80808080u;
            if (LW(b + 92) != color) SW(b + 92, color), SB(b + 43, 7);
        }
    // and Help, the screen's own word (LanguageID 12000) with its icon to the left of it
    bool on_help = false;
    if (chunk)
        for (u32 o = LW(chunk + 32); o && o != chunk + 32; o = LW(o))
            if ((s8)LB(o + 40) == 1 && LW(o + 96) == 12000 && (s8)LB(o + 41) == 1) {
                const float hx = drawn_x(o), hy = fl(o + 52) * (448.0f / 480.0f);
                on_help = inside && x >= hx - 30 && x < hx + hint_reach(o, 40) && y >= hy - 8 && y < hy + 20;
                const u32 color = on_help ? 0x80004080u : 0x80808080u;
                if (LW(o + 92) != color) SW(o + 92, color), SB(o + 43, 7);
                break;
            }
    // and the two players' car select's Next and Back of each half (c2p_hints_mouse)
    const int on_c2p = c2p_hints_mouse(inside, x, y);
    // and the race's results screens' Previous and Next (results_hints), hints as Back and Help are (the user, 2026-12-01: "in a race
    // these hints do not answer the mouse: make them highlight under the pointer and work"). The pointer on one turns it orange as
    // Back's word does; its icon is a letter of its own text and keeps the hint's colour (native_icon_colour). A click is its button:
    // Previous Triangle (the screen's LeaveScreen, the one before), Next Cross (Select, the next one). A text's top is its y; the
    // icon is at its left end. Its zone is as high as the word's capitals and no more (the user, 2026-12-11: "the mouse zone not
    // above or below the capitals"): on his picture they stand y + 8.5 .. y + 20.5 of the 448, both hints alike.
    int on_step = 0;                        // 1 Previous, 2 Next
    if (chunk) {
        static std::unordered_map<u32, u32> own;        // a hint's colour of its own, as the layout has it
        float best = 1e9f;
        u32 hint[2] = {}, home[2] = {};
        for (u32 o = LW(chunk + 32); o && o != chunk + 32; o = LW(o)) {
            if ((s8)LB(o + 40) != 1) continue;
            const u32 id = LW(o + 96);
            if (id != (u32)kHintPrevious && id != (u32)kHintNext) continue;
            if (LW(o + 8) == c2p_hash(0, 1) || LW(o + 8) == c2p_hash(1, 1)) continue;     // (the two players' car select's: on_c2p)
            const int k = id == (u32)kHintNext;
            u32 &mine = own[o];
            if (LW(o + 92) != 0x80004080u) mine = LW(o + 92);
            hint[k] = o, home[k] = mine;
            if ((s8)LB(o + 41) != 1) continue;          // (Previous is hidden on the first screen)
            const float hx = drawn_x(o), hy = fl(o + 52) * (448.0f / 480.0f);
            const float w = (float)(s32)pc_call(fn::ObjectWidth, o) * 0.8f, d = std::fabs(y - (hy + 14.5f));
            if (inside && x >= hx - 4 && x < hx + w + 4 && d < 6.0f && d < best) best = d, on_step = k + 1;
        }
        for (int k = 0; k < 2; k++) {
            const u32 o = hint[k];
            if (!o) continue;
            const bool lit = on_step == k + 1;
            const u32 color = lit ? 0x80004080u : home[k];
            if (LW(o + 92) != color) SW(o + 92, color), SB(o + 43, 7);
            if (lit) native_icon_colour(o, home[k]);
        }
    }
    // and the port's own hints of the Delete key: the three objects under a layout of the player's own, the word on a page
    // of the profiles (not while a name is typed there: the button is the letters' then)
    bool on_edit = false, on_delete = false;
    if (screen_name().rfind("Joystick Config Port", 0) == 0) {
        static const u32 word_hash = pc_hash("PC_EDIT_WORD");
        const u32 lay = find_menu_screen(CONFIG_SCREEN);
        const u32 word = lay ? find_object(lay, word_hash, 1) : 0;
        if (word && (s8)LB(word + 41) == 1) {       // (the word with its icon to the left of it, as Back and Help are)
            const float ex = drawn_x(word), ey = fl(word + 52) * (448.0f / 480.0f);
            on_edit = inside && x >= ex - 30 && x < ex + hint_reach(word, 44) && y >= ey - 8 && y < ey + 20;
            const u32 color = on_edit ? 0x80004080u : 0x80808080u;
            if (LW(word + 92) != color) SW(word + 92, color), SB(word + 43, 7);
        }
    } else {
        g_mouse_edit = false;               // (a click nobody took: the layouts' screen went away under it)
    }
    if (!on_edit && chunk && !pc_name_grid_up() && screen_name().rfind("Joystick Config Port", 0) != 0) {
        static const u32 del_hash = pc_hash("PC_DEL_TEXT");
        const u32 o = find_object(chunk, del_hash, 1);
        if (o && (s8)LB(o + 41) == 1) {
            const float dx = drawn_x(o), dy = fl(o + 52) * (448.0f / 480.0f);
            on_delete = inside && x >= dx - 30 && x < dx + hint_reach(o, 60) && y >= dy - 8 && y < dy + 20;
            const u32 color = on_delete ? 0x80004080u : 0x80808080u;
            if (LW(o + 92) != color) SW(o + 92, color), SB(o + 43, 7);
        }
    }
    // and the jukebox's Shuffle: a click is Square, its button (jukebox.cpp, message 10)
    bool on_shuffle = false;
    if (chunk) {
        static const u32 shuf_hash = pc_hash("PC_SHUF_TEXT");
        const u32 o = find_object(chunk, shuf_hash, 1);
        if (o && (s8)LB(o + 41) == 1) {
            const float sx = drawn_x(o), sy = fl(o + 52) * (448.0f / 480.0f);
            on_shuffle = inside && x >= sx - 30 && x < sx + hint_reach(o, 60) && y >= sy - 8 && y < sy + 20;
            const u32 color = on_shuffle ? 0x80004080u : 0x80808080u;
            if (LW(o + 92) != color) SW(o + 92, color), SB(o + 43, 7);
        }
    }
    // and Next on the car select, the track select and the event tree (add_next_hints): a tap is Cross. On whichever of them is
    // shown, the screen of the menu or one beside it
    bool on_next = false;
    if (chunk) {
        static const u32 next_hash = pc_hash("PC_NEXT_TEXT");
        u32 o = find_object(chunk, next_hash, 1);
        if (!o && window_finger())
            for (u32 h : visible_screens())
                if (const u32 vs = find_menu_screen(h); vs && (o = find_object(vs, next_hash, 1))) break;
        if (o && (s8)LB(o + 41) == 1) {
            const float sx = drawn_x(o), sy = fl(o + 52) * (448.0f / 480.0f);
            on_next = inside && x >= sx - 30 && x < sx + hint_reach(o, 40) && y >= sy - 8 && y < sy + 20;
            const u32 color = on_next ? 0x80004080u : 0x80808080u;
            if (LW(o + 92) != color) SW(o + 92, color), SB(o + 43, 7);
        }
    }
    // A finger's arrow: its button. A row's arrow on the menu up is the row's Left / Right at once (the menu's own handler, as the
    // mouse's), any other the pad's press (the car select, the track select, the lap window: their screens' own handlers of it).
    // Held on an arrow, it repeats: the first after 0.4 s, then every 0.12 s, as a held button of the game's repeats.
    // The mouse's the same, but for the arrows of the rows of the menu that is up, which have their own way below: the car select's,
    // the track select's and the lap window's could not be pressed by it at all, a click there was Cross and went on.
    FingerArrow tapped;
    const auto arrow_at = [&](float ax, float ay, FingerArrow &a) {
        if (!finger_arrow_at(ax, ay, a)) return false;
        return window_finger() || !a.row || !chunk || find_menu_screen(a.screen) != chunk;
    };
    static bool finger_arrow_repeated;
    const auto arrow_press = [&](const FingerArrow &a) {
        if (a.row && direct && gesture == 0 && find_menu_screen(a.screen) == chunk && !fov_row_highlighted(menu)) {
            pc_call(0x16a458, menu, 0, a.button == PCB_LEFT ? 5 : 6, 1);
            return true;
        }
        return mouse_press(a.button, a.port);
    };
    {
        static std::chrono::steady_clock::time_point next_at;
        static int held_button = -1;
        static bool was_held;
        float hx, hy;
        FingerArrow h;
        const auto now = std::chrono::steady_clock::now();
        const bool held = window_finger() ? window_finger_held(hx, hy) : left && inside;
        if (!window_finger()) hx = x, hy = y;
        if (held && !was_held) finger_arrow_repeated = false;      // (a new touch: what the last one repeated is behind)
        was_held = held;
        // (not an arrow that stays by its own row: the highlight may be on another row, and a tap goes there first)
        if (held && arrow_at(hx, hy, h) && !h.fixed) {
            if (h.button != held_button) held_button = h.button, next_at = now + std::chrono::milliseconds(400);
            else if (now >= next_at && arrow_press(h)) {
                next_at = now + std::chrono::milliseconds(120);
                finger_arrow_repeated = true;
                pending = -1, click = false;
                return;
            }
        } else {
            held_button = -1;
        }
    }
    if (pressed && on_next) {
        if (mouse_press(PCB_CROSS, 0)) pending = -1, click = false;
    } else if (pressed && on_c2p) {
        if (mouse_press(on_c2p % 2 ? PCB_CROSS : PCB_TRIANGLE, on_c2p <= 2 ? 0 : 1)) pending = -1, click = false;     // (c2p_hint_press)
    } else if (pressed && on_shuffle) {
        if (g_mouse_wait <= 0) {
            g_mouse_out[0] = 1 << PCB_SQUARE;
            g_mouse_wait = 4;
            pending = -1, click = false;
        }
    } else if (pressed && (on_edit || on_delete)) {
        (on_edit ? g_mouse_edit : g_mouse_delete) = true;
        pending = -1, click = false;
    } else if (pressed && on_step) {
        if (g_mouse_wait <= 0) {
            g_mouse_out[0] = 1 << (on_step == 1 ? PCB_TRIANGLE : PCB_CROSS);
            g_mouse_wait = 4;
            pending = -1, click = false;
        }
    } else if (pressed && (on_back || on_help)) {
        if (g_mouse_wait <= 0) {
            g_mouse_out[0] = 1 << (on_back ? PCB_TRIANGLE : PCB_CIRCLE);
            g_mouse_wait = 4;
            pending = -1;
        }
    } else if (pressed && inside && window_finger() && finger_arrow_repeated) {
        finger_arrow_repeated = false;      // (held on an arrow, it repeated: the lift is no press of its own)
        pending = -1, click = false;
    } else if (pressed && inside && arrow_at(x, y, tapped)) {
        pending = -1, click = false;
        arrow_press(tapped);
        return;
    } else if (pressed && inside && window_finger() && direct && LW(menu + 20) == JUKEBOX_SCREEN && jukebox_tap(chunk, menu, x, y, hovered)) {
        pending = -1, click = false;
        return;
    } else if (pressed && inside) {
        // the arrows of a row's value
        static u32 left_arrow, right_arrow;
        if (!left_arrow) left_arrow = pc_hash("LEFT_ARROW"), right_arrow = pc_hash("RIGHT_ARROW");
        int arrow = 0;
        if (chunk)
            for (int side = 0; side < 2 && !arrow; side++) {
                u32 o = find_object(chunk, side ? right_arrow : left_arrow);
                if (!o || (s8)LB(o + 41) != 1) continue;
                float ax = drawn_x(o), ay = fl(o + 52) * (448.0f / 480.0f) + 6.0f;
                if (x > ax - 16 && x < ax + 24 && y > ay - 16 && y < ay + 16) arrow = side ? 2 : 1;
            }
        if (arrow && direct && !fov_row_highlighted(menu)) {
            pc_call(0x16a458, menu, 0, arrow == 1 ? 5 : 6, 1);      // the row's Left or Right
            return;
        } else if (!arrow && direct && hovered >= 0) {
#ifdef HP2_DEBUGCAM
            if (go(hovered) && !photo_menu_click(menu)) menu_select(menu);
#else
            if (go(hovered)) menu_select(menu);     // the row's Select; the screen may be another after it
#endif
            return;
        } else if (arrow && g_mouse_wait <= 0) {
            g_mouse_out[0] = 1 << (arrow == 1 ? PCB_LEFT : PCB_RIGHT);
            g_mouse_wait = 4;
        } else if (!arrow && (hovered >= 0 || !count)) {
            click = true;
            if (hovered >= 0) pending = hovered, tries = count + 2;
        }
    }
    if (g_mouse_wait > 0) return;
    // a finger's swipe (window_android.inc): across, a row's Left / Right in a menu (its value: the race's options), else the pad's
    // press that way (the car select: the car across, its colour up and down)
    if (const int sw = window_finger_swipe(); sw >= 0) {
        pending = -1, click = false;
        if (gesture == 0 && direct && (sw == PCB_LEFT || sw == PCB_RIGHT)) {
            pc_call(0x16a458, menu, 0, sw == PCB_LEFT ? 5 : 6, 1);
            return;
        }
        // the two players' car select: a swipe that began on the lower half is player 2's (its half, 0x18dc8e53, from 240 of 480)
        int port = 0;
        float fx, fy;
        if (screen_visible(0x18dc8e53u) && window_finger_swipe_from(fx, fy) && fy >= 224.0f) port = 1;
        g_mouse_out[port] = 1 << sw;
        g_mouse_wait = 4;
        return;
    }
    if (press_up_soon) {
        press_up_soon = false;
        g_mouse_out[0] = 1 << PCB_UP;
        g_mouse_wait = 4;
        return;
    }
    if (const int wheel = window_wheel()) {     // the wheel moves the selection, a list with it
        pending = -1;
        if (direct) {
#ifdef HP2_DEBUGCAM
            if (photo_pause_menu(menu)) {
                photo_menu_step(menu, wheel < 0);
                return;
            }
#endif
            pc_call(0x16a458, menu, 0, wheel > 0 ? 3 : 4, 1);
            return;
        }
        g_mouse_out[0] = 1 << (wheel > 0 ? PCB_UP : PCB_DOWN);
        g_mouse_wait = 4;
        return;
    }
    // A row pointed at on one screen is not a row of the next: when the screen under the pointer changed to one with fewer rows before the
    // selection got there, the walk below, which ends on that row, never ended, and the game stood still with it.
    if (pending >= count || current >= count) pending = -1;
    if (pending >= 0 && count && current >= 0 && pending != current && tries > 0) {
        // Straight towards the row, a press at a time, never round over an end (as go above: a short page refuses that)
        g_mouse_out[0] = 1 << (pending > current ? PCB_DOWN : PCB_UP);
        g_mouse_wait = 4;
        tries--;
        return;
    }
    if (click && (pending < 0 || !count || pending == current)) {
        g_mouse_out[0] = 1 << PCB_CROSS;
        g_mouse_wait = 4;
        pending = -1;
    }
    click = false;
    // Reached, or given up: from here the selection is the keys' again, until the mouse moves.
    if (pending == current || tries <= 0) pending = -1;
}

// ---- Player Names, with the keyboard, for both players --------------------------------------
// The game answers each row only from its own player's pad and types on its letter grid. Here any device has every row. With the keyboard or the mouse in use
// the name is typed on the keyboard; with a gamepad the game's letter grid opens, as on the PS2, and any pad works it for either player.
// The names live in Fred (0x2fc050): at +0x10d90, 1744 bytes on for player 2. tKeyboard's limit stays: 7 characters, which the race's HUD has room for.
static const u32 NAME_ROW_1 = 0x52e039f3, NAME_RED = 0x71450a81, NAME_BLUE = 0x71572302;
#undef NAME_MAX                                  // (Linux's limits.h has one: Android)
static const int NAME_BLURB = 356, NAME_MAX = 7;
static const u32 kFredNames = 0x2fc050 + 0x10d90;
static bool g_name_typing;
static u32 g_name_screen;                       // the screen the name is typed on
static int g_name_player;

static void name_typing_begin(bool keep)
{
    g_name_typing = true;
    g_name_screen = pc_screen_hash();
    window_text_begin(keep);
}

// While a name is typed the game hears no key, no mouse and no gamepad, and it is this screen's ticks that end it: should the
// screen go away under it, the typing goes with it.
static void name_typing_watch()
{
    if (!g_name_typing || pc_screen_hash() == g_name_screen) return;
    fprintf(stderr, "menus: the screen a name was typed on has gone: the typing is over\n");
    g_name_typing = g_name_armed = false;
    window_text_end();
}

bool pc_typing() { return g_name_typing || g_grid_kb || tap_keyboard(); }

static u32 name_object(u32 self, int player)
{
    u32 project = find_project(FRONTB_PROJECT), s = project ? find_screen(project, LW(self + 4)) : 0;
    return s ? find_object(s, player ? NAME_BLUE : NAME_RED, 1) : 0;
}

static std::string player_name(int player) { return pc_str(kFredNames + (u32)player * 1744); }

void HOOK_HandleEvent__9NameEntry13ScreenMessageP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0], msg = c.r[5].w[0], data = c.r[6].w[0];
    g_ne_kb = !g_name_typing && LW(self) ? self + 8 : 0, g_ne_kb_at = std::chrono::steady_clock::now();
    if (g_name_typing) g_name_armed = true;
    if (g_name_typing) {
        // the keyboard is the name's; the screen's animations go on, and the grid's own, which pulses the bar under the place typed
        const u32 kb = self + 8;
        if (msg != 18) {
            if (msg <= 10) SW(data + 8, 1);
            return;
        }
        orig(c);
        if (name_by_grid()) {                       // a gamepad's button (or a finger): the screen's own grid, with what is typed
            g_name_typing = false;
            window_text_end();
            g_edit.cur = (int)g_edit.text.size();
            kb_typed_show(kb);
            pc_call(0x1454e8, LW(kb), GRID_GROUP, 1);
            SW(self, 1);                            // NameEntry: the grid is up, the events are its
            pc_call(0x16d448, 0x31a6e8);            // as NameEntry::MaybeActivateKeyboard does with it
            return;
        }
        pc_call(0x24ca60, kb);                      // tKeyboard::Tick: the screen ticks it only while its grid is up
        bool done = false, keep = false;
        bool typed = false;
        while (const int ch = window_text_next()) {
            if (ch == 13 || ch == 27) {
                done = true, keep = ch == 13;
                break;
            }
            g_edit.key(ch);
            typed = true;
        }
        if (typed) kb_typed_show(kb);
        if (!done) return;
        g_name_typing = false;
        window_text_end();
        const std::string text = g_edit.name();
        pc_call(0x24c5d0, kb, (u32)g_name_player, 0);       // tKeyboard::SetVisible(off): the name's own text is back
        keep = keep && !text.empty();
        if (keep) {
            u8 *name = host(kFredNames + (u32)g_name_player * 1744);
            memset(name, 0, 11);
            memcpy(name, text.data(), text.size());
        }
        if (u32 o = name_object(self, g_name_player)) set_text(o, player_name(g_name_player));
        blurb_text(self + NAME_BLURB, keep ? "The name is set." : "The name stays as it was.");
        pc_call(fn::BlurbAnimate, self + NAME_BLURB);
        return;
    }
    g_name_armed = LW(self) != 0;
    if (LW(self)) {
        // The screen's own grid is up. A key brings the keyboard back, with what the grid has; Back leaves the name as it was (the
        // game takes it by Back, message 17, having no other way out: here only the grid's last key takes it).
        const u32 kb = self + 8, player = LW(kb + 4);
        const bool to_keys = !name_by_grid();
        if (to_keys || msg == 17) {
            if (to_keys && msg != 18) {             // the key's own event is not the grid's; the change is made on the tick
                if (msg <= 10) SW(data + 8, 1);
                return;
            }
            g_name_player = (int)player;
            if (to_keys) {
                orig(c);
                g_edit = NameEdit();
                g_edit.max = 7;
                g_edit.text = pc_str(kb + 0x84);
                if (g_edit.text.size() > 7) g_edit.text.resize(7);
                g_edit.cur = (int)g_edit.text.size();
                pc_call(0x1454e8, LW(kb), GRID_GROUP, 0);
                SW(self, 0);
                pc_call(0x16d448, 0);
                name_typing_begin(true);
                kb_typed_show(kb);
                blurb_text(self + NAME_BLURB, "Type the new name. Enter sets it, Esc leaves it.");
                pc_call(fn::BlurbAnimate, self + NAME_BLURB);
                return;
            }
            pc_call(0x24c5d0, kb, player, 0);       // tKeyboard::SetVisible(off)
            SW(self, 0);
            pc_call(0x16d448, 0);
            if (u32 o = name_object(self, (int)player)) set_text(o, player_name((int)player));
            SW(data + 8, 0);
            SW(data + 12, 0x1d);
            blurb_text(self + NAME_BLURB, "The name stays as it was.");
            pc_call(fn::BlurbAnimate, self + NAME_BLURB);
            return;
        }
    }
    if (msg <= 10 && LW(self)) SW(data + 4, (u32)g_name_player);     // the letter grid is up: it hears the player whose name it is
    if (msg <= 10 && !LW(self)) {
        const u32 row = LW(data) - NAME_ROW_1;     // 0 and 1 player 1's name and gender, 2 and 3 player 2's
        if (row < 4) {
            const int player = row >= 2 ? 1 : 0;
            SW(data + 4, (u32)player);              // the game's test of the pad: it is that player's
            if (msg == 1 && !(row & 1)) g_name_player = player;
            if (msg == 1 && !(row & 1) && !name_by_grid()) {
                g_name_player = player;
                pc_call(0x24c708, self + 8, (u32)player);   // tKeyboard::Activate: the places and the bar, in this player's row
                kb_typed_begin(self + 8);
                kb_typed_show(self + 8);
                name_typing_begin(false);
                blurb_text(self + NAME_BLURB, "Type the new name. Enter sets it, Esc leaves it.");
                pc_call(fn::BlurbAnimate, self + NAME_BLURB);
                return;
            }
        }
    }
    orig(c);
}

// ---- saving and loading, at the speed of a disc ---------------------------------------------
// The card's screens wait seconds on a timer so that a message can be read and the PS2's card can catch up. Here the timers have always run out, the messages
// that only say what is going on do not show, a file already there is overwritten, and "Saved" is a word in the corner. Errors and questions stay.
static const u32 CardStartWrite = 0x246b10;

void HOOK_HandleEvent__12MemcardSaver13ScreenMessageP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 self = c.r[4].w[0];
    if (c.r[5].w[0] == 18) SW(self + 12, LW(gp() - 19608) - 40000);
    orig(c);
    const u32 ret = c.r[2].w[0];
    if (LW(self + 16) == 7) pc_call(CardStartWrite, self);      // the overwrite question was not put
    c.r[2].d[0] = sx32(ret);
}

void HOOK_HandleEvent__13MemcardLoader13ScreenMessageP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    if (c.r[5].w[0] == 18) SW(c.r[4].w[0] + 12, LW(gp() - 19608) - 40000);
    orig(c);
}

void HOOK_DisplayMessage__15MemcardPrompteriii(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    switch (c.r[5].w[0]) {
    case 151005:                        // Saved
        native_notice_saved();
        return;
    case 151001: case 151002: case 151003: case 151004: case 151013:    // Loading, Loaded, no save file, Saving, Checking
        return;
    }
    orig(c);
}

void HOOK_DisplayYesNoMessage__15MemcardPrompteriiiii(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    if (c.r[5].w[0] == 151020) return;  // overwrite the file? It is this profile's
    orig(c);
}

// ---- the game's Autosave, silent ----------------------------------------------------------------------
// Wherever the game saves by its "Autosave" screen (leaving Audio, Display, the Controller's screens, the names, the
// calibration: PushScreenOntoStack("Autosave"), so going back passes through it; and the screens after a race:
// ChangeToScreen("Autosave") and then SetAutosaveCompletionCallback), the screen is an empty one (0xfa2ac5c6) shown while the
// save is written: a black moment between the screens (the user, 2026-11-28: "a black screen for a split second between the
// screens; the save is a rudiment with our settings; everywhere it is used I want only a silent save"). Its Autosaver
// (0x247b48..0x247d98) writes Fred and, on the first tick after, calls its completion callback if one was set, else
// MoveBackScreen(1). Here the screen is not entered: the port writes the profile's save (pcsettings.cpp, the same image as the
// game's, to the profile's save.dat) and a frame later does what the Autosaver would have done. A completion callback set meanwhile
// (no Autosaver is up for it to go into) is kept for that frame. Without a profile in Fred the game's own way is left. And when the
// port's write fails (no room on the disk, a folder that may not be written to) the game's own screen comes after all: it tries
// itself, and says what is wrong and asks when it cannot (the user, 2026-12-24: "show it only if there is a failure").
static bool g_autosave_done;                // the save written in place of the screen: the Autosaver's end, next frame
static u32 g_autosave_callback;

void HOOK_ChangeToScreen__17FlailerScreenListPCci(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 name = c.r[5].w[0];
    if (name && pc_str(name) == "Autosave" && pc_profile_save_ready() && pc_save_profile_now()) {
        g_autosave_done = true;
        g_autosave_callback = 0;
        return;
    }
    orig(c);
}

void HOOK_SetAutosaveCompletionCallback__FPFv_v(Ctx &c, void (*orig)(Ctx &))
{
    if (g_autosave_done && !LW(gp() - 15080)) {     // no Autosaver: the screen was not entered
        g_autosave_callback = c.r[4].w[0];
        return;
    }
    orig(c);
}

static void autosave_frame()
{
    if (!g_autosave_done) return;
    g_autosave_done = false;
    const u32 cb = g_autosave_callback;
    g_autosave_callback = 0;
    if (cb) pc_call(cb);
    else pc_call(0x170320, 1);              // MoveBackScreen(1)
}

// once per frame in the frontend: the test hook HP2_PCGOTO=<screen name>[,<tick>]
void HOOK_Tick__17FlailerScreenList(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    static const char *go = getenv("HP2_PCGOTO");
    static int tick;
    italic_fonts_narrow();                  // before the frame's texts are laid out
    start_row_frame();
    const u32 list = c.r[4].w[0];
    orig(c);
    song_window_fade(list);
    notices_frame();
    pc_language_apply();                   // hp2.ini's language, once the frontend runs
    pc_paint_buttons();
    hints_follow();
    carsel2p_frame();
    next_hints_frame();
    mouse_frame();
    list_frame();
    list_names();
    row_runs_frame();
    grid_typed_frame();
    row_edit_frame();
    debug_menu_esc_frame();
    autosave_frame();
    start_row_frame();
    for (auto &f : g_frame_fns) f();
    if (screen_name() != "Joystick PreConfig") g_controller_away++;         // (HOOK_JoystickPreConfigHandleEvent: the screen is new)
    if (g_calibration_watch && --g_calibration_watch == 0)
        fprintf(stderr, "menus: half a second after the wheels' Calibration was chosen the screen is \"%s\"\n", screen_name().c_str());
    if (g_pc_ui_dirty.exchange(false)) pc_refresh_page();
    if (go && ++tick == (strchr(go, ',') ? atoi(strchr(go, ',') + 1) : 900)) {
        std::string name(go, strchr(go, ',') ? (size_t)(strchr(go, ',') - go) : strlen(go));
        pc_call(fn::ChangeToScreen, gstr(name), 1);
    }
}
