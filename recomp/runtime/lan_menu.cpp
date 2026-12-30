// The pages of Multiplayer > LAN, made of the game's own Options screen (pcmenu.h). Each is a function that fills a page from what is known now; a frame of
// the menus makes the page that is up again when that has changed (follow), and brings the player to the lobby and out of it.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "hw.h"
#include "lan_choice.h"
#include "lan_firewall.h"
#include "lan_hub.h"
#include "lan_race.h"
#include "lan_sock.h"
#include "lan_wire.h"
#include "lan_words.h"
#include "pcconfig.h"
#include "pcmenu.h"
#include "race_mods.h"

namespace {
const char *const MULTIPLAYER = "PC Multiplayer", *const HOME = "PC LAN", *const NAMING = "PC LAN Session", *const HOST = "PC LAN Host", *const FOUND = "PC LAN Found", *const ENTER = "PC LAN Enter",
           *const LOBBY = "PC LAN Lobby", *const RULES = "PC LAN Rules", *const MY_CAR = "PC LAN Car", *const EXTRAS = "PC LAN Extras";
const char *const kOnlyHost = "Only the host changes the race.", *const kNotReady = "The LAN is not ready yet: try again.",
           *const kInOneAlready = "You are in a session already: leave it first.";

// ---- what the pages are about ------------------------------------------------------------------------------------------------------------------------
const LanRoom &room() { return lan_view().room; }
bool in_room() { return room().in; }
bool we_host() { return in_room() && room().hosts; }
bool we_wait() { return in_room() && !room().mine(); }                          // for the next race: this one began without us
bool is_open() { return room().phase == LAN_OPEN; }
int starts_in() { return in_room() && is_open() ? lan_seconds(room().start_at, lan_now()) : 0; }
bool settled() { return in_room() && (!is_open() || starts_in()); }             // nothing of the race changes now
bool in_series() { return in_room() && room().round > 0; }
bool rules_settled() { return settled() || in_series(); }                       // a series is raced by the rules it began with
bool we_are_out() { const LanSeat *me = room().mine(); return in_series() && me && me->part == LAN_IS_OUT; }
bool ready_to_look() { return lan_view().link == LanView::ON; }

// The race's settings: the lobby's, or those of the session that Host Game will open. The extras and the filter are kept in hp2.ini
LanRules g_draft;
bool g_has_password;                            // the session that is ours has one
const LanRules &rules() { return in_room() ? room().rules : g_draft; }
bool ours_to_set() { return !in_room() || we_host(); }
bool extras() { return rules().mods & OPT_CARS; }
void tidy(LanRules &r)
{
    const bool round = lan_circuits_only(r.kind);
    if (!lan_track((int)r.tn) || (round && lan_track_there((int)r.tn))) r.tn = (uint32_t)lan_track_beside((int)r.tn, 1, round);
    r.track = lan_track_name((int)r.tn), r.there = lan_track_there((int)r.tn);
    r.most = std::min(r.most, lan_most_players(r.kind)), r.bots = std::min(r.bots, lan_most_bots(r.kind));
    if (r.cop2 == r.cop) r.cop2.clear();
    lan_plan(r, (uint32_t)lan_now());
    if (!lan_class((int)r.cls)) r.cls = LAN_ANY_CLASS;
    r.mods = lan_mods(r.mods), r.filter = (uint32_t)lan_filter((int)r.filter);
    const std::vector<int> cars = lan_cars((int)r.cls, r.mods & OPT_CARS);
    if (std::find(cars.begin(), cars.end(), lan_car_of(r.car_for_all).type) == cars.end()) r.car_for_all.clear();
}
void set(const std::function<void(LanRules &)> &how)
{
    const auto all = [&how](LanRules &r) { how(r), tidy(r); };
    if (in_room()) lan_client()->change(all), lan_look();
    else all(g_draft);
    if ((int)rules().mods == g_cfg.lan_mods && (int)rules().filter == g_cfg.lan_filter) return;
    g_cfg.lan_mods = (int)rules().mods, g_cfg.lan_filter = (int)rules().filter;
    pc_config_save();
}

// ---- cars -----------------------------------------------------------------------------------------------------------------------------------------------
LanCar g_car;                                   // ours: -1 the race's number picks it, or its paint
LanCar g_police;                                // and as the police (Be the Cop)
std::string g_car_told;
bool be_the_cop() { return rules().kind == LAN_COP; }
bool two_cops() { return be_the_cop() && rules().cops > 1; }
int cops_now() { return !be_the_cop() ? 0 : std::min((int)lan_cops(rules().cops, (uint32_t)(room().taken + room().bots)), room().taken); }         // with who is in the lobby
bool is_the_cop(const std::string &name)        // by the host's word
{
    return !name.empty() && ((cops_now() > 0 && rules().cop == name) || (cops_now() > 1 && rules().cop2 == name));
}
bool any_cop() { return (cops_now() > 0 && rules().cop.empty()) || (cops_now() > 1 && rules().cop2.empty()); }     // the race picks one of them
int car_for_all() { return lan_car_of(rules().car_for_all).type; }
int car_shown(const std::string &word)          // whose word it is races with this one, -1: not known before the race
{
    if (car_for_all() >= 0) return car_for_all();
    const int type = lan_car_of(word).type;
    return type >= 0 && lan_in_class(type, (int)rules().cls) && (type < 64 || extras()) ? type : -1;
}
std::string car_words(int type) { return type < 0 ? "Random" : lan_car_name(type); }
// to the host, whenever it is another: a car that the race has not (any more) is none
void tell_our_car()
{
    if (!in_room()) return;
    if (is_open() && g_car.type >= 0 && car_for_all() < 0 && car_shown(lan_word_of(g_car)) < 0) g_car = LanCar();
    LanCar c = g_car;
    if (c.type < 0 && car_for_all() >= 0 && c.paint >= 0) c.type = car_for_all();                 // our paint, on the host's car
    const std::string word = lan_word_of(c, be_the_cop() ? g_police : LanCar());
    if (word != g_car_told) lan_client()->car(g_car_told = word), lan_look();
}
int car_to_paint() { return car_for_all() >= 0 ? car_for_all() : g_car.type; }
std::string paint_words()
{
    if (car_to_paint() < 0 || g_car.paint < 0) return "Random";
    const std::vector<std::string> names = lan_paints(car_to_paint(), extras());
    return (size_t)g_car.paint < names.size() ? names[(size_t)g_car.paint] : "Random";
}
// the next of a list that begins with "none", -1
int beside(const std::vector<int> &list, int now, int way)
{
    const int n = (int)list.size() + 1, at = (int)(std::find(list.begin(), list.end(), now) - list.begin()) + 1;        // (not in it: as none)
    const int to = ((at % n) + way + n) % n;
    return to ? list[(size_t)to - 1] : -1;
}
std::string shorter(const std::string &s, size_t room)              // "Quicksilver..." (no letter of several bytes cut in two)
{
    if (s.size() <= room) return s;
    size_t n = room > 3 ? room - 3 : 0;
    while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return s.substr(0, n) + "...";
}

// ---- rows ----------------------------------------------------------------------------------------------------------------------------------------------
typedef std::function<std::string()> Words;
typedef std::function<void()> Deed;
PcRow button(const std::string &label, const char *help, Deed deed) { return {label, help, nullptr, [deed](int) { deed(); }}; }
// shows something, and Select may do something about it
PcRow shows(const std::string &label, Words help, Words value, Deed deed = [] {})
{
    PcRow r = {label, "", value, [deed](int) { deed(); }};
    r.select_only = true, r.blurb_if = help;
    return r;
}
Words says(const std::string &text) { return [text] { return text; }; }
PcRow choice(const std::string &label, Words help, Words value, std::function<void(int way)> step)
{
    PcRow r = {label, "", value, [step](int d) { step(d < 0 ? -1 : 1); }};
    r.blurb_if = help;
    return r;
}
// of the race: the host's to change
PcRow setting(const char *label, Words help, Words value, std::function<void(LanRules &, int way)> step)
{
    PcRow r = ours_to_set() ? choice(label, help, value, [step](int way) { set([&](LanRules &rules) { step(rules, way); }); })
                            : shows(label, help, value, [] { pc_set_blurb(kOnlyHost); });
    r.disabled = rules_settled;
    return r;
}
PcRow setting(const char *label, const char *help, Words value, std::function<void(LanRules &, int way)> step) { return setting(label, says(help), value, step); }
PcRow on_off(const char *label, const char *help, uint32_t bit, bool on = true)          // on: with the bit
{
    return setting(label, help, [bit, on] { return std::string(((rules().mods & bit) != 0) == on ? "On" : "Off"); }, [bit](LanRules &r, int) { r.mods ^= bit; });
}
PcRow extras_row(size_t letters)
{
    return shows("Extras", says(ours_to_set() ? "Select: extra cars, Speed Boost, effects, filters and more, the same for everybody." : "What the host has set for everybody. Select: all of it."),
                 [letters] { return mods_words(rules().mods, (int)rules().filter, letters); }, [] { pc_open_page(EXTRAS); });
}
void not_in_a_race(PcPage &);

// ---- from page to page: Back goes to Multiplayer and the main menu, however we came ------------------------------------------------------------------------
u32 screens() { return LW(g_pc_ctx->r[28].w[0] - 21324); }          // the game's list of screens to go back to: 12 of 32 letters, +384 how many
// Cut back to the main menu, or what is opened from here would lie on what was open, and Back lead round in circles. After a race the game makes its
// menus from this list, and shows nothing at all if the main menu is not in it
void to(const char *page)
{
    std::vector<std::string> under;
    const u32 list = screens();
    int main = -1;
    for (int i = 0, n = list ? std::min((int)LW(list + 384), 12) : 0; i < n; i++) if (pc_str(list + 32 * (u32)i) == "New Main Menu") main = i;
    if (main >= 0) SW(list + 384, (u32)main + 1);
    else under.push_back("New Main Menu");
    under.push_back(MULTIPLAYER);
    if (page != HOME) under.push_back(HOME);
    pc_open_page_under(under, page);
}
void to_lobby_or_home() { to(in_room() ? LOBBY : HOME); }
void not_in_a_race(PcPage &page) { page.rows.push_back(button("Not in a session", "Host a game or join one first.", [] { to(HOME); })); }

// ---- text typed in a row: on the keyboard, or by the game's letter grid with a gamepad --------------------------------------------------------------------
const char *g_typed = "";                       // the label of the row it is typed in, whose own value is out of the way meanwhile
Words unless_typed(const char *label, Words value) { return [label, value] { return pc_name_grid_up() && g_typed == label ? std::string() : value(); }; }
void type_in(const char *label, const char *help, std::function<void(const std::string &)> taken, const std::string &start = "")
{
    g_typed = label;
    pc_name_grid([taken](const std::string &text) { if (!text.empty()) taken(text); pc_refresh_page(); }, window_input_kind() == 1 || window_finger(), help,
                 "Pick the letters. The last key of the grid takes them.", start);
    pc_refresh_page();
}
template <size_t N> void keep(char (&word)[N], const std::string &text) { snprintf(word, N, "%s", text.c_str()), pc_config_save(); }
std::string without(const std::string &text, const char *letters)
{
    std::string s;
    for (const char c : text) if (!strchr(letters, c)) s += c;
    return s;
}
const char *const SESSION = "Session Name", *const ADDRESS = "TCP/IP connection", *const PASSWORD = "Password";
const char *const kTypePassword = "Type the password. Enter takes it, Esc leaves it.";
const char *g_type_on = "";                     // begin_typing: on this page, since when, and at last
int64_t g_type_from, g_type_at;
void type_soon(const char *page) { g_type_on = page, g_type_from = lan_now(), g_type_at = 0; }

// ---- Multiplayer, and LAN ---------------------------------------------------------------------------------------------------------------------------------
void fill_multiplayer(PcPage &page)
{
    page.rows.push_back(button("LAN", "Races on your own network, up to 8 players. One hosts, the others see the session and join.", [] {
        if (in_room()) to(LOBBY);
        else if (lan_open()) pc_open_page(HOME);
    }));
}

std::string g_addresses;                        // this computer's, as the page was opened
std::string address_says()                      // what the computer whose address was typed answers
{
    const std::string at = g_cfg.lan_address, word = lan_view().address_word;
    if (word == "race") return "A session is open at " + at + ": see Join Game.";
    if (word == "free") return at + " is there, but no session is open on it now.";
    if (word == "silent") return "No answer from " + at + ": no session is open there, or its firewall holds the game back.";
    return "";
}
// Windows' firewall, when it keeps the others from a race hosted here. The game changes nothing of it: the player is told
void add_firewall(PcPage &page, bool in_lobby)
{
    const FwState now = lan_client() ? lan_firewall() : FW_ALL_OPEN;
    if (now == FW_ALL_OPEN || (now == FW_WILL_ASK && !in_lobby)) return;        // (it asks as the first race opens)
    const bool asks = now == FW_WILL_ASK;
    page.rows.push_back(shows("Firewall",
                              says(asks ? "Windows asks whether to let the game through: allow it. Its window may be behind the game."
                                        : now == FW_CLOSED ? "Nobody can see or join a session on this computer. Select: what to do."
                                                           : "On some of your networks nobody can join you. Select: what to do."),
                              says(asks ? "Windows is asking" : now == FW_CLOSED ? "Blocks the game" : "Partly open"), [asks] {
                                  pc_tell("Firewall", asks ? "Windows asks whether to let the game through. Alt+Tab shows its window: allow it there."
                                                           : "In Windows open: Windows Security, Firewall, Allow an app through firewall. Tick Need for Speed: Hot Pursuit 2 (speed.exe) and both kinds of network.");
                              }));
}
void fill_home(PcPage &page)
{
    if (in_room()) page.rows.push_back(button("Your session", "Back to the session you are in.", [] { to(LOBBY); }));
    add_firewall(page, false);
    PcRow host = button("Host Game", "Open a session for up to 8 players. Windows may ask to let the game through: allow it.", [] {
        if (!ready_to_look()) return pc_set_blurb(kNotReady);
        type_soon(NAMING);
        pc_open_page(NAMING);
    });
    PcRow join = button("Join Game", "The sessions open on your network now.", [] { pc_open_page(FOUND); });
    PcRow address = shows(ADDRESS, [] {
        const std::string answer = address_says();
        return answer.empty() ? "To a session that Join Game does not show (Radmin, Tailscale), by its host's address. Select: type it." : answer;
    }, unless_typed(ADDRESS, [] { return std::string(g_cfg.lan_address[0] ? g_cfg.lan_address : "None"); }), [] {
        type_in(ADDRESS, "Type the host's address, as 192.168.0.5. Enter takes it, Esc leaves it.", [](const std::string &text) {
            LanAddr a;
            if (!lan_addr(text, a)) return pc_set_blurb("That is no address: four numbers with dots between them, as 192.168.0.5.");
            keep(g_cfg.lan_address, a.text()), lan_names();
            pc_set_blurb("A session open there shows in Join Game.");
        }, g_cfg.lan_address);
    });
    for (PcRow *r : {&host, &join, &address}) r->disabled = in_room, page.rows.push_back(*r);
    page.rows.push_back(shows("Your address", [] {
        if (g_addresses.empty()) return std::string("This computer is on no network.");
        const size_t others = g_addresses.find(", ");
        return "Others type it if they do not see your session." + (others == std::string::npos ? "" : " On other networks: " + g_addresses.substr(others + 2) + ".");
    }, [] { return g_addresses.empty() ? "No network" : g_addresses.substr(0, g_addresses.find(',')); }));
}

// ---- Join Game --------------------------------------------------------------------------------------------------------------------------------------------
std::string g_wanted, g_try;                    // the session chosen, and the password typed for it
void enter()
{
    g_has_password = false;
    pc_set_blurb("Joining...");
    if (lan_client()) lan_client()->enter(g_wanted, g_try);
}
std::string joining(const LanCard &c)           // "Host: Anna. Knockout, the first race on Outback, 3 / 8 players."
{
    return "Host: " + c.host + ". " + lan_kind_name(c.kind) + ", " + lan_race_road(c) + ", " + std::to_string(c.players) + " / " + std::to_string(c.most) + " players" + (c.bots ? ", " + lan_count(c.bots, "computer racer") : "") + ".";
}
void fill_found(PcPage &page)
{
    if (!ready_to_look()) return page.rows.push_back(button("Not connected", "Not connected. Select tries again.", [] { lan_open(); }));
    for (const LanOpenRace &race : lan_view().races) {
        const std::string id = race.card.id;
        const bool locked = race.card.locked;
        // (one that we cannot race in: why, in place of its track)
        page.rows.push_back(shows(lan_race_title(race.card), says(!race.unfit.empty() ? lan_unfit_words(race.unfit) : joining(race.card) + (locked ? " It asks for its password." : "")),
                                  says(race.unfit.empty() ? lan_race_details(race.card) : "Host has " + race.unfit), [id, locked] {
                                      if (in_room()) return pc_set_blurb(kInOneAlready);
                                      g_wanted = id, g_try.clear();
                                      locked ? (type_soon(ENTER), pc_open_page(ENTER)) : enter();
                                  }));
    }
    if (!page.rows.empty()) return;
    page.rows.push_back(button("No open sessions", "", [] {}));
    page.rows.back().blurb_if = [] {
        const std::string answer = address_says();
        return answer.empty() ? "Nobody is hosting. The list updates itself." : answer;
    };
}
void type_password_to_enter()
{
    type_in(PASSWORD, kTypePassword, [](const std::string &text) {
        g_try = without(text, " ");
        if (!g_try.empty()) enter();
    });
}
void fill_enter(PcPage &page)
{
    page.rows.push_back(shows(PASSWORD, says("The session's own, from its host. Select: type it."), unless_typed(PASSWORD, [] { return g_try; }), type_password_to_enter));
    page.rows.push_back(button("Join", "With this password.", [] {
        if (in_room()) pc_set_blurb(kInOneAlready);
        else if (g_try.empty()) pc_set_blurb("Type the session's password first.");
        else enter();
    }));
}
// ---- the session's name, before its settings ---------------------------------------------------------------------------------------------------------------
std::string session_name()                      // the last one, or ours: so many letters as can be typed
{
    const std::string own = lan_my_name(), race = own + "'s race";
    return g_cfg.lan_session[0] ? std::string(g_cfg.lan_session) : race.size() <= 15 ? race : own;
}
bool g_named;                                   // it is typed: the settings are next
void type_session()
{
    type_in(SESSION, "Type the session's name. Enter goes on, Esc leaves it.", [](const std::string &text) {
        std::string s = without(text, ";%");                                    // (what hp2.ini and the game have a use of their own for)
        s.erase(0, std::min(s.find_first_not_of(' '), s.size()));
        if (s.empty()) return;
        if (s != session_name()) keep(g_cfg.lan_session, s);
        g_named = true;
    }, session_name());
}
void fill_naming(PcPage &page)
{
    page.rows.push_back(shows(SESSION, says("What the others see in Join Game. Select: type another one."), unless_typed(SESSION, session_name), type_session));
    PcRow on = button("Continue", "The race's settings, then the session opens.", [] { pc_open_page(HOST); });
    on.bold = true;
    page.rows.push_back(on);
}
// Two pages are for typing, so that begins by itself: once the page has slid in and no question is over it. Off it, or 3 s later, it does not
void begin_typing()
{
    if (g_named && !pc_name_grid_up()) {
        g_named = false;
        if (pc_page_row(NAMING) >= 0) pc_open_page(HOST);
    }
    if (!g_type_from) return;
    const int64_t t = lan_now();
    if (pc_asking() || pc_name_grid_up() || pc_page_row(g_type_on) != 0) {
        g_type_at = 0;
        if (t - g_type_from > 3000) g_type_from = 0;
    } else if (!g_type_at) g_type_at = t + 400;
    else if (t >= g_type_at) g_type_from = 0, g_type_on == ENTER ? type_password_to_enter() : type_session();
}

// Be the Cop: one of the players, or any of them; who is the other cop is not offered
PcRow cop_row(const char *label, std::string LanRules::*who, std::string LanRules::*other)
{
    return setting(label, ours_to_set() ? "Who is the police: one of the players, or any of them by chance." : "Who is the police.",
                   [who] { return (rules().*who).empty() ? std::string("Random") : rules().*who; }, [who, other](LanRules &r, int way) {
                       std::vector<std::string> names = {""};
                       if (!in_room()) names.push_back(lan_my_name());
                       for (const LanSeat &s : room().seats) if (s.slot >= 0 && !s.bot) names.push_back(s.name);
                       if (r.cops > 1 && !(r.*other).empty()) names.erase(std::remove(names.begin(), names.end(), r.*other), names.end());
                       const size_t at = (size_t)(std::find(names.begin(), names.end(), r.*who) - names.begin()) % names.size();
                       r.*who = names[(at + names.size() + (size_t)way) % names.size()];
                   });
}

// ---- the race's settings, on Host Game and in the lobby ----------------------------------------------------------------------------------------------------
void add_settings(PcPage &page)
{
    const bool ours = ours_to_set(), series = lan_series(rules().kind);
    page.rows.push_back(setting("Race Type", [] {
        static const char *const words[] = {
            "One race.", "One race with the police after everybody: up to 6 racers, and police cars to make it 8.",
            "One or two players are the police and have to stop all the others before the time runs out.",
            "Race after race, the last one of each is out. Who is left at the end wins.", "One race: the last one to end each lap is out of it.",
            "Several races with points: 10, 6, 4, 3, 2 and 1 for the first six. The most points win."};
        return std::string(words[rules().kind < LAN_KINDS ? rules().kind : 0]);
    }, [] { return std::string(lan_kind_name(rules().kind)); }, [](LanRules &r, int way) {
        do r.kind = (r.kind + LAN_KINDS + (uint32_t)way) % LAN_KINDS;
        while (in_room() && room().taken > (int)lan_most_players(r.kind));
    }));
    if (be_the_cop()) {
        page.rows.push_back(setting("Cops", "How many players are the police. Two need 4 cars or more in all: with fewer there is one.",
                                    [] { return std::string(!two_cops() ? "1" : in_room() && cops_now() < 2 ? "2, from 4 cars" : "2"); }, [](LanRules &r, int) { r.cops = r.cops > 1 ? 1 : 2; }));
        page.rows.push_back(cop_row(two_cops() ? "First Cop" : "Cop", &LanRules::cop, &LanRules::cop2));
        if (two_cops()) page.rows.push_back(cop_row("Second Cop", &LanRules::cop2, &LanRules::cop));
    }
    page.rows.push_back(setting(series ? "First Track" : "Track", lan_circuits_only(rules().kind) ? "The race's track, one of those that go round." : series ? "The first race's track." : "The race's track.",
                                [] { return rules().track; }, [](LanRules &r, int way) { r.tn = (uint32_t)lan_track_beside((int)r.tn, way, lan_circuits_only(r.kind)); }));
    page.rows.push_back(setting("Direction", "Which way round the track.", [] { return std::string(rules().rev ? "Reverse" : "Forward"); }, [](LanRules &r, int) { r.rev = !r.rev; }));
    if (series)
        page.rows.push_back(setting("Next Tracks", "The races after the first one: each on another track, or all on the same.", [] { return std::string(rules().same ? "The same" : "Random"); },
                                    [](LanRules &r, int) { r.same = !r.same; }));
    if (rules().kind == LAN_TOURNAMENT)
        page.rows.push_back(setting("Races", "How many races, 3 to 8.", [] { return std::to_string(rules().races); }, [](LanRules &r, int way) {
            r.races = (uint32_t)std::clamp((int)r.races + way, (int)kLanFewestRaces, (int)kLanMostRaces);
        }));
    page.rows.push_back(setting("Laps", rules().kind == LAN_LAP_KNOCKOUT ? "One less than there are racers: each lap one is out." : series ? "Two, or one on a track that does not go round." : "How many laps.", [] {
        return rules().kind == LAN_LAP_KNOCKOUT ? std::string("Racers less one") : std::to_string(lan_laps(rules().kind, rules().laps, 2, rules().there));
    }, [](LanRules &r, int way) { r.laps = (uint32_t)std::clamp((int)r.laps + way, 1, (int)kLanMostLaps); }));
    if (!lan_free_laps(rules().kind)) page.rows.back().disabled = [] { return true; };
    page.rows.push_back(setting("Players", !ours ? "Players in it, and how many can join." : be_the_cop() ? "How many can join, 2 to 7: the police has a car of the game's with it."
                                            : rules().kind == LAN_HOT_PURSUIT ? "How many can join, 2 to 6: the police has the other places of 8." : "How many can join, 2 to 8.",
                                [] { return (in_room() ? std::to_string(room().taken) + " / " : "") + std::to_string(rules().most); },
                                [](LanRules &r, int way) { r.most = (uint32_t)std::clamp((int)r.most + way, std::max(2, room().taken), (int)lan_most_players(r.kind)); }));
    page.rows.push_back(setting("Computer Racers", be_the_cop() ? "Racers driven by the computer: the police has to stop them too. They make room for the players who join."
                                                                : "Racers driven by the computer. They make room for the players who join.", [] {
        const int wanted = (int)rules().bots, now = in_room() ? room().bots : wanted;
        return !wanted ? std::string("None") : std::to_string(wanted) + (now < wanted ? ", room for " + std::to_string(now) : "");
    }, [](LanRules &r, int way) { r.bots = (r.bots + lan_most_bots(r.kind) + 1 + (uint32_t)way) % (lan_most_bots(r.kind) + 1); }));
    if (rules().bots) {
        page.rows.push_back(setting("Computer Skill", "How well the computer's racers drive.", [] {
            static const char *const words[] = {"Easy", "Medium", "Hard"};
            return std::string(words[std::min(rules().bot_skill, 2u)]);
        }, [](LanRules &r, int way) { r.bot_skill = (std::min(r.bot_skill, 2u) + 3 + (uint32_t)way) % 3; }));
        page.rows.push_back(setting("Catch-up", "On: the computer's racers wait for the players and catch up with them. Off: they drive as well as they can.",
                                    [] { return std::string(rules().catch_up ? "On" : "Off"); }, [](LanRules &r, int) { r.catch_up = !r.catch_up; }));
    }
    page.rows.push_back(setting("Car Restrictions", "Which cars the players may choose.", [] { return std::string(lan_class_name((int)rules().cls)); },
                                [](LanRules &r, int way) { r.cls = (uint32_t)lan_class_beside((int)r.cls, way); }));
    page.rows.push_back(setting("Car for all", ours ? "One car for everybody (Left / Right), or the players choose." : "The car everybody races, or the players choose.",
                                [] { return car_for_all() < 0 ? "Players choose" : lan_car_name(car_for_all()); }, [](LanRules &r, int way) {
                                    r.car_for_all = lan_word_of({beside(lan_cars((int)r.cls, r.mods & OPT_CARS), lan_car_of(r.car_for_all).type, way), -1});
                                }));
    page.rows.push_back(on_off("Damage", "The cars show their damage.", OPT_DAMAGE));
    page.rows.push_back(on_off("Traffic", "Other cars on the road, the same ones for everybody.", OPT_TRAFFIC));
    if (lan_free_police(rules().kind)) page.rows.push_back(on_off("Police", "Police cars chase who speeds. Racers and police: 8 cars in all, none with 8 racers.", OPT_POLICE));
    page.rows.push_back(extras_row(22));
}
bool g_extras_of_lobby;                           // the page was opened in one
void fill_extras(PcPage &page)
{
    g_extras_of_lobby = in_room();
    page.rows.push_back(on_off("Extra Cars & Liveries", "The BMW M5 and Z8 NFS Editions and fourteen more paints can be chosen.", OPT_CARS));
    page.rows.push_back(on_off("Speed Boost", "In every car: 4 s of boost, then 6 s until the next one.", OPT_BOOST));
    static const uint32_t kHandling[] = {0, OPT_HANDLING, OPT_HANDLING | OPT_EXTREME};
    const auto handling = [](uint32_t mods) { return !(mods & OPT_HANDLING) ? 0 : mods & OPT_EXTREME ? 2 : 1; };
    page.rows.push_back(setting("Handling", "How all the cars drive, or each player's own choice (Car settings).",
                                [handling] { static const char *const words[] = {"Players choose", "Classic", "Extreme"}; return std::string(words[handling(rules().mods)]); },
                                [handling](LanRules &r, int way) { r.mods = (r.mods & ~kHandling[2]) | kHandling[(handling(r.mods) + 3 + way) % 3]; }));
    page.rows.push_back(on_off("Collisions", "Off: the players' cars go through each other.", OPT_GHOSTS, false));
    page.rows.push_back(setting("Effect", "One of the game's effects or of Photo Mode's, for everybody.", [] { return std::string(kModEffects[mods_effect(rules().mods)].name); }, [](LanRules &r, int way) {
        const uint32_t to = (mods_effect(r.mods) + kModEffectCount + (uint32_t)way) % kModEffectCount;
        r.mods = (r.mods & ~OPT_EFFECT) | to << OPT_EFFECT_SHIFT;
    }));
    page.rows.push_back(setting("Filter", "One of Photo Mode's filters, for everybody.", [] { return std::string(kPhotoFilters[lan_filter((int)rules().filter)].name); },
                                [](LanRules &r, int way) { r.filter = (uint32_t)(((int)r.filter + kPhotoFilterCount + way) % kPhotoFilterCount); }));
}

// ---- Host Game --------------------------------------------------------------------------------------------------------------------------------------------
void type_our_password()
{
    type_in(PASSWORD, kTypePassword, [](const std::string &text) {
        const std::string s = without(text, " ");
        if (s.empty()) return;
        g_cfg.lan_locked = 1;
        keep(g_cfg.online_password, s);
        pc_set_blurb("The sessions you open have this password from now on.");
    }, g_cfg.online_password);
}
void fill_host(PcPage &page)
{
    g_draft.mods = (uint32_t)g_cfg.lan_mods, g_draft.filter = (uint32_t)g_cfg.lan_filter, g_draft.session = session_name();
    for (std::string *cop : {&g_draft.cop, &g_draft.cop2}) if (*cop != lan_my_name()) cop->clear();
    tidy(g_draft);
    PcRow start = button("Start Host", "Open the session: others can see it and join.", [] {
        if (in_room()) return to(LOBBY);
        if (!ready_to_look()) return pc_set_blurb(kNotReady);
        g_has_password = g_cfg.lan_locked != 0;
        pc_set_blurb("Opening the session...");
        lan_client()->host(g_draft, g_has_password ? g_cfg.online_password : "");
    });
    start.bold = true;
    page.rows.push_back(start);
    add_settings(page);
    PcRow password = {PASSWORD, "With one, only who knows it can join. Left and Right: with or without. Select: type it.",
                      unless_typed(PASSWORD, [] { return std::string(g_cfg.lan_locked ? g_cfg.online_password : "None"); }), [](int d) {
                          if (!d) return type_our_password();
                          g_cfg.lan_locked = !g_cfg.lan_locked;
                          pc_config_save();
                      }};
    password.select_opens = true;
    page.rows.push_back(password);
}

// ---- the lobby --------------------------------------------------------------------------------------------------------------------------------------------
int g_to_remove = -1;                           // the player whose row asks "Kick?", and until when
std::string g_to_remove_name;
int64_t g_to_remove_until;
bool away() { const LanSeat *me = room().mine(); return me && me->away; }
bool ready() { const LanSeat *me = room().mine(); return me && me->ready; }
bool too_few() { return room().taken < 2 && !in_series(); }      // (a series goes on with one player and the computer's)
bool can_remove(int slot) { return we_host() && !room().seats[slot].host && !room().seats[slot].bot && room().phase != LAN_RACING; }
std::string players()
{
    return std::to_string(room().taken) + " / " + std::to_string(rules().most) + " players" + (room().bots ? ", " + lan_count((uint32_t)room().bots, "computer racer") : "") + ".";
}
std::string waiting()
{
    const size_t n = room().waiting.size();
    return !n ? "" : n == 1 ? " 1 waits for the next race." : " " + std::to_string(n) + " wait for the next race.";
}
std::string how_it_is(const LanSeat &s)
{
    if (s.bot) return s.part == LAN_IS_OUT ? "Out" : s.done && !is_open() ? "Finished" : "Computer";
    if (is_open()) return !s.here ? "At results" : in_series() && s.part == LAN_IS_OUT ? "Out" : s.host ? "Host" : s.away ? "Away" : s.ready ? "Ready" : "Waiting";
    if (room().phase == LAN_LOADING) return s.loaded ? "Loaded" : "Loading";
    if (s.part == LAN_IS_OUT) return "Out";
    return lan_view().racing && (lan_view().left >> s.slot & 1) ? "Left" : s.done ? "Finished" : "Racing";
}
void remove(int slot)
{
    const std::string name = room().seats[slot].name;
    if (g_to_remove == slot && lan_now() < g_to_remove_until) {
        g_to_remove = -1;
        lan_client()->remove(slot);
        pc_set_blurb(name + " is removed from the session.");
    } else {
        g_to_remove = slot, g_to_remove_name = name, g_to_remove_until = lan_now() + 4000;
        pc_set_blurb("Remove " + name + "? Select again.");
    }
    pc_refresh_page();
}
// "2. Boris - Corvette Z06", "Ready" in the middle, "45 ms" at the right end: the row's name has room for 31 letters
PcRow player_row(const LanSeat &s, int row)
{
    const int slot = s.slot;
    const int type = is_the_cop(s.name) ? lan_police_of(s.car).type : car_shown(s.car);
    const std::string car = is_the_cop(s.name) && type < 0 ? "Police" : car_words(type), number = std::to_string(slot + 1) + ". " + s.name;
    const size_t room_left = number.size() < 31 ? 31 - number.size() : 0;
    const std::string label = room_left < 9 ? shorter(number, 31) : number + " - " + shorter(type < 0 ? car : lan_car_model(type), room_left - 3);
    PcRow player = shows(label, says(s.bot ? s.name + " is driven by the computer. How many there are: Race settings." : slot == room().slot ? "You: " + car + "." : can_remove(slot) ? "Select: kick " + s.name + " (select twice)." : s.name + ": " + car + "."),
                 [slot, row] {
                     if (slot == g_to_remove) return std::string("Kick? Select again");
                     return can_remove(slot) && pc_page_row(LOBBY) == row ? std::string("Kick") : how_it_is(room().seats[slot]);
                 },
                 [slot] { if (can_remove(slot) && room().seats[slot].slot == slot) remove(slot); });
    player.before = [slot] { return rules().kind == LAN_TOURNAMENT && slot != g_to_remove ? std::to_string(room().seats[slot].points) + " p" : std::string(); };
    player.beside = [slot] {
        const uint32_t ping = room().seats[slot].ping;
        return ping ? std::to_string(std::min(ping, 999u)) + " ms" : std::string();
    };
    return player;
}
std::string race_number() { return "Race " + std::to_string(room().round) + " of " + std::to_string(room().rounds); }
PcRow start_row()
{
    const int wait = starts_in();
    PcRow r = button(wait ? "Cancel start (" + std::to_string(wait) + " s)" : "Start Race", "", [] {
        if (too_few()) return pc_set_blurb("Wait for at least one more player.");
        pc_set_blurb(starts_in() ? "Start cancelled." : "The race starts in 10 s. Select again: cancel.");
        lan_client()->start();
    });
    r.blurb_if = [] {
        if (too_few()) return players() + " Waiting for players to join.";
        if (const int s = starts_in()) return "Starts in " + std::to_string(s) + " s with who is ready. Select: cancel the start.";
        if (in_series()) return race_number() + ": it starts by itself when everyone is ready.";
        const bool all = std::all_of(room().seats, room().seats + kLanSeats, [](const LanSeat &s) { return s.slot < 0 || s.host || s.ready; });
        return players() + waiting() + (all ? " Everyone is ready: start!" : " Start: the race starts in 10 s with who is ready.");
    };
    return r;
}
PcRow ready_row()
{
    return choice("Ready", [] {
        if (const int s = starts_in()) return "Starts in " + std::to_string(s) + " s" + (ready() ? ". Ready No: sit this one out." : ": select Ready to race.");
        if (away()) return std::string("Away (no key for a while): select Ready to race again.");
        return players() + waiting() + (ready() ? " Ready: the host starts the race." : " Not ready: select Ready to race.");
    }, [] { return std::string(away() ? "Away" : ready() ? "Yes" : "No"); }, [](int) { lan_client()->ready(!ready()); });
}
std::string our_car_words()                     // "Corvette Z06, Quicksilver Met...", as long as the longest of the rows
{
    const int type = car_to_paint();
    if (type < 0) return "Random";
    const std::string model = lan_car_model(type), paint = paint_words();
    return model + ", " + shorter(paint == "Random" ? "Random colour" : paint, std::max<size_t>(30 - std::min<size_t>(model.size() + 2, 30), 8));
}
// "Coastal Parklands, Fwd, 2 laps", "Be the Cop, Coastal Parklands", "Tournament, race 2 of 5"
std::string race_words()
{
    const LanRules &r = rules();
    if (r.kind == LAN_SINGLE) return r.track + (r.rev ? ", Rev, " : ", Fwd, ") + lan_count(r.laps, "lap");
    const std::string kind = std::string(lan_kind_name(r.kind)) + ", ";
    return kind + (in_series() ? "race " + std::to_string(room().round) + " of " + std::to_string(room().rounds) : r.kind == LAN_TOURNAMENT ? lan_count(r.races, "race") : r.track);
}
std::string race_help()
{
    if (in_series() && !rules().stops.empty()) {
        const LanStop &next = rules().stops[(room().round - 1) % rules().stops.size()];
        return race_number() + ": " + next.track + (next.rev ? ", Reverse" : ", Forward") + ". Select: all the settings.";
    }
    return we_host() ? "Select: the race's type, track, laps, players, cars, damage, traffic and extras." : "The race the host chose. Select: its settings.";
}
void fill_lobby(PcPage &page)
{
    if (!in_room()) return not_in_a_race(page);
    const auto race_is_on = [] { return !is_open(); };
    if (we_wait()) page.rows.push_back(shows("Waiting for the next race", says("This race is on: you join the lobby when it ends."), says("Race on")));
    else if (!is_open())
        page.rows.push_back(shows("Race on", [] { return "The race is on: the lobby opens again when it ends." + waiting(); },
                                  [] { return std::string(room().phase == LAN_LOADING ? "Loading" : "Racing"); }));
    else if (we_host()) page.rows.push_back(start_row());
    else if (we_are_out()) page.rows.push_back(shows("Out of the Knockout", says("It goes on without you. You race again when it is over."), [] { return "Race " + std::to_string(room().round) + " / " + std::to_string(room().rounds); }));
    else page.rows.push_back(ready_row());
    if (we_host() && in_series() && is_open())
        page.rows.push_back(button(std::string("End the ") + lan_kind_name(rules().kind), "No more races of it: the settings can be changed again.", [] {
            pc_ask("LAN", std::string("End the ") + lan_kind_name(rules().kind) + " here?", [](bool yes) { if (yes && lan_client()) lan_client()->enough(), lan_look(); });
        }));
    if (we_host() && is_open() && room().taken < kLanSeats) add_firewall(page, true);
    PcRow car = shows("Car settings", [] {
        return std::string(starts_in() ? "The race is about to start: the cars are set." : car_for_all() >= 0 ? "The host picked the car for this race. Select: your colour." : "Select: your car and its colour.");
    }, [] { return is_the_cop(lan_view().me) ? g_police.type < 0 ? std::string("Police, Random") : lan_car_name(g_police.type) : our_car_words(); }, [] { pc_open_page(MY_CAR); });
    car.disabled = settled;
    page.rows.push_back(car);
    PcRow race = shows("Race settings", race_help, race_words, [] { pc_open_page(RULES); });
    race.disabled = race_is_on;
    page.rows.push_back(race);
    if ((rules().mods & kPageMods) || rules().filter) page.rows.push_back(extras_row(30)), page.rows.back().disabled = race_is_on;
    for (const LanSeat &s : room().seats) if (s.slot >= 0) page.rows.push_back(player_row(s, (int)page.rows.size()));
    page.help = {we_host() ? "\x86 Start or cancel, the race's settings, or kick a player" : "\x86 Ready or not ready", "\x82 \x83 Choose a row", "\x84 \x85 Change your car",
                 "\x87 Leave the session"};
}
PcRow done_row() { return button("Done", "Back to the lobby.", [] { to(LOBBY); }); }
void fill_rules(PcPage &page)
{
    if (!in_room()) return not_in_a_race(page);
    add_settings(page);
    if (we_host() && g_has_password) page.rows.push_back(shows(PASSWORD, says("Tell it to who should join."), [] { return std::string(g_cfg.online_password); }));
    page.rows.push_back(done_row());
}

// ---- Your car ---------------------------------------------------------------------------------------------------------------------------------------------
void fill_my_car(PcPage &page)
{
    if (!in_room()) return not_in_a_race(page);
    const bool given = car_for_all() >= 0, handling_given = rules().mods & OPT_HANDLING;
    page.rows.push_back(shows("Car Restrictions", says("Which cars can be chosen (the host's to set)."), [] { return std::string(lan_class_name((int)rules().cls)); },
                              [] { pc_set_blurb(we_host() ? "Change it in the lobby's Race settings: Car Restrictions." : "Only the host changes the car restrictions."); }));
    const char *const picked = "The host picked the car for this race: choose its colour.";
    PcRow car = choice(given ? "Car (Locked)" : "Car", says(given ? picked : "Left / Right: your car (Random: the race picks)."), [] { return car_words(car_to_paint()); }, [given, picked](int way) {
        if (given) return pc_set_blurb(picked);
        g_car = {beside(lan_cars((int)rules().cls, extras()), g_car.type, way), -1};
        tell_our_car();
    });
    car.disabled = [] { return !is_open(); };
    PcRow paint = choice("Colour", says("Left / Right: its colour."), paint_words, [](int way) {
        if (car_to_paint() < 0) return pc_set_blurb("Choose a car first.");
        const int n = (int)lan_paints(car_to_paint(), extras()).size() + 1;
        g_car.paint = (std::min(g_car.paint, n - 2) + 1 + n + way) % n - 1;                          // Random, then each
        tell_our_car();
    });
    paint.disabled = [] { return settled() || car_to_paint() < 0; };
    static const char *const kGears[] = {"Automatic", "Manual", "Semi-Auto"};
    PcRow gears = choice("Transmission", says("Left / Right: the gears, kept for your next races."), [] { return std::string(kGears[std::clamp(g_cfg.online_gears, 0, 2)]); },
                         [](int way) { g_cfg.online_gears = (std::clamp(g_cfg.online_gears, 0, 2) + 3 + way) % 3, pc_config_save(); });
    PcRow handling = choice(handling_given ? "Handling (Locked)" : "Handling", says(handling_given ? "The host has set it for this race." : "Left / Right: how your car drives, kept for your next races."),
                            [handling_given] { return std::string((handling_given ? (rules().mods & OPT_EXTREME) != 0 : lan_own_extreme()) ? "Extreme" : "Classic"); },
                            [handling_given](int) { if (!handling_given) lan_own_extreme(!lan_own_extreme()); });
    handling.disabled = [handling_given] { return handling_given; };
    PcRow police = choice("Police Car", says("Left / Right: what you drive when you are the police (Random: the race picks)."), [] { return car_words(g_police.type); }, [](int way) {
        g_police = {beside(lan_cars(LAN_POLICE, false), g_police.type, way), -1};
        tell_our_car();
    });
    police.disabled = settled;
    const bool the_cop = is_the_cop(lan_view().me), may_be = the_cop || any_cop();
    if (!the_cop) page.rows.push_back(car), page.rows.push_back(paint);
    if (may_be) page.rows.push_back(police);
    for (const PcRow &r : {gears, handling, done_row()}) page.rows.push_back(r);
}

// ---- the pages, kept up with what they show ----------------------------------------------------------------------------------------------------------------
struct Page {
    const char *name, *title;
    void (*fill)(PcPage &);
    size_t rows;                                // that its screen is made with, at the least
    bool compact, typing, of_lobby;
    std::vector<std::string> help;
};
const std::vector<std::string> kHelpOfSettings = {"\x82 \x83 Choose a setting", "\x84 \x85 Change it", "\x86 Done: back to the lobby", "\x87 Back to the lobby"},
                               kHelpOfCar = {"\x82 \x83 Choose a row", "\x84 \x85 Change it", "\x86 Done: back to the lobby", "\x87 Back to the lobby"},
                               kHelpOfLobby = {"\x86 Start, open the race's settings, or kick (twice)", "\x82 \x83 Choose a row", "\x84 \x85 Change your car", "\x87 Leave the session"};
const Page kPages[] = {
    {MULTIPLAYER, "Multiplayer", fill_multiplayer, 8, false, false, false, {}},
    {HOME, "LAN", fill_home, 8, false, true, false, {}},
    {ENTER, "Join Game", fill_enter, 8, false, true, false, {}},
    {NAMING, "Host Game", fill_naming, 8, false, true, false, {}},
    {HOST, "Host Game", fill_host, 8, false, true, false, {}},
    {FOUND, "Join Game", fill_found, 14, true, false, false, {}},
    {LOBBY, "LAN", fill_lobby, 16, true, false, true, kHelpOfLobby},
    {RULES, "Race settings", fill_rules, 8, false, false, true, kHelpOfSettings},
    {MY_CAR, "Your car", fill_my_car, 8, false, false, true, kHelpOfCar},
    {EXTRAS, "Extras", fill_extras, 8, false, false, false, {}},
};
const Page *page_called(const std::string &screen)
{
    for (const Page &p : kPages) if (screen == p.name) return &p;
    return nullptr;
}
bool of_a_lobby(const Page &p) { return p.of_lobby || (p.name == EXTRAS && g_extras_of_lobby); }

// What the rows of a page are made of, in a word: another one, and they are made again. (The highlight: "Kick" is on the row it is on)
std::string g_made_of;
std::string made_of(const Page &p)
{
    std::string s = p.name;
    for (const int n : {(int)lan_view_no(), starts_in(), (int)lan_firewall(), (int)rules().kind, (int)rules().cops, (int)rules().bots, g_to_remove, p.name == LOBBY && we_host() ? pc_page_row(LOBBY) : 0}) s += ' ' + std::to_string(n);
    return s;
}
void fill(const Page &p, PcPage &page)
{
    g_made_of = made_of(p);
    page.rows.clear();
    p.fill(page);
}

// is it the same row, with other words? (the start counts down, a player changes cars)
std::string row_key(const std::string &label)
{
    const size_t end = !label.empty() && isdigit((unsigned char)label[0]) ? label.find('.') : label.find(" (");
    return end != std::string::npos && (isdigit((unsigned char)label[0]) || !label.compare(0, 6, "Cancel")) ? label.substr(0, end) : label;
}
void make_again(const Page &p)
{
    PcPage *page = pc_find_page(p.name);
    if (!page) return;
    static int were_settled;                    // the rows that go grey with it are the same ones by their names
    const int now_settled = settled() + 2 * in_series();
    const std::vector<PcRow> was = page->rows;
    fill(p, *page);
    const bool same = were_settled == now_settled && std::equal(was.begin(), was.end(), page->rows.begin(), page->rows.end(), [](const PcRow &a, const PcRow &b) { return row_key(a.label) == row_key(b.label); });
    were_settled = now_settled;
    same ? pc_refresh_page() : pc_reshape_page();
}
// The page that is up shows what is so, and its help line too, which the game writes only as the highlight comes to a row
void follow(const Page &p)
{
    static std::pair<const Page *, int> at;
    static std::string help;
    const int row = pc_page_row(p.name);
    if (p.name == MULTIPLAYER || row < 0 || pc_name_grid_up()) return;
    if (g_to_remove >= 0 && (lan_now() >= g_to_remove_until || room().seats[g_to_remove].name != g_to_remove_name)) g_to_remove = -1;
    if (made_of(p) != g_made_of) make_again(p);
    const PcPage *page = pc_find_page(p.name);
    if (row >= (int)page->rows.size()) return;
    const PcRow &r = page->rows[(size_t)row];
    const std::string words = r.blurb_if ? r.blurb_if() : r.blurb;
    if (at == std::make_pair(&p, row) && words != help) pc_set_blurb(words);
    at = {&p, row}, help = words;
}
// Windows' firewall is looked at as a page that tells of it opens, and every few seconds while it is not open
void watch_the_firewall(const Page *p)
{
    static int64_t looked;
    static bool was;
    const bool now = p && lan_client() && (p->name == HOME || (p->name == LOBBY && we_host()));
    if (now && (!was || (lan_firewall() != FW_ALL_OPEN && lan_now() - looked > 5000))) looked = lan_now(), lan_firewall_look(g_cfg.lan_port);
    was = now;
}

bool g_to_the_lobby;                            // we have come into one
bool g_after_a_race;
void menus_frame()
{
    if (!g_pc_ctx) return;
    lan_race_menus();
    static bool was_in;
    if (in_room() && !was_in) {
        static std::string last;
        if (room().id != last) last = room().id, g_car = g_police = LanCar();   // (another session: our car is chosen for it anew)
        g_to_the_lobby = true, g_car_told = "?";                                // (and said, whichever it is)
    }
    was_in = in_room();
    if (lan_race() || pc_racing()) return;
    const std::string screen = pc_screen();
    if (screen.empty()) return;                 // (the menus are being made)
    if (g_after_a_race) {
        g_after_a_race = g_to_the_lobby = false;
        if (in_room() || lan_client()) to_lobby_or_home();
        return;
    }
    const Page *const page = page_called(screen);
    if (page || screen == "New Main Menu") {
        if (g_to_the_lobby) {
            g_to_the_lobby = false;
            if (in_room() && page != page_called(LOBBY)) return to(LOBBY);
        }
    }
    tell_our_car();
    begin_typing();
    if (in_room()) pc_page_title(LOBBY, rules().session);
    // a series is over: the next one is raced on other tracks
    static uint32_t rounds;
    if (we_host() && rounds && !room().rounds && lan_series(rules().kind) && !rules().same) set([](LanRules &r) { r.stops.clear(); });
    rounds = in_room() ? room().rounds : 0;
    watch_the_firewall(page);
    if (page && !pc_asking() && !(of_a_lobby(*page) && !in_room())) follow(*page);
    // a word of the host's to who is out of its session: in a window of its own once the lobby's pages are gone
    static std::string alert;
    static int64_t alert_until;
    if (const std::string word = lan_alert(); !word.empty()) alert = word, alert_until = lan_now() + 60000;
    if (!alert.empty() && lan_now() > alert_until) alert.clear();
    if (!page || pc_asking()) return;
    if (of_a_lobby(*page) && !in_room()) return to(HOME);                       // its host has closed it
    if (page->name == HOME && !lan_client()) lan_open();                        // (the game came back here by itself, after a race)
    if (page->name == HOME && !in_room() && !alert.empty()) pc_tell("LAN", alert), alert.clear();
}
}   // namespace

void lan_race_over() { g_after_a_race = true; }
void lan_menu_open()                            // main menu > Multiplayer
{
    if (in_room()) to(LOBBY);
    else pc_open_page(MULTIPLAYER);
}
void lan_menu_register()
{
    lan_results_memory();
    for (const Page &p : kPages) {
        PcPage &page = pc_add_page(p.name, p.title);
        page.rows.assign(p.rows, PcRow{"-", "", nullptr, nullptr});
        page.compact = p.compact, page.typing = p.typing, page.help = p.help;
        page.on_open = [&p](PcPage &opened) {
            g_to_remove = -1;
            if (p.name == HOME) g_addresses = lan_my_addresses();
            fill(p, opened);
        };
        if (p.name == LOBBY)                    // Back leaves the race, and asks first
            page.on_back = [] {
                if (!in_room()) return to(HOME);
                pc_ask("LAN", !we_host() ? "Leave this session?" : is_open() ? "Leave and close this session?" : "Leave and close this session? Its race ends for everybody.", [](bool yes) { if (yes) lan_client()->leave(), lan_look(), to(HOME); });
            };
        else if (p.of_lobby) page.on_back = to_lobby_or_home;
    }
    pc_on_frame(menus_frame);
}
