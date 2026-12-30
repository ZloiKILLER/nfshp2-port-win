#include "lan_race.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "hw.h"
#include "lan_cars.h"
#include "lan_choice.h"
#include "lan_hub.h"
#include "lan_police.h"
#include "lan_words.h"
#include "pcconfig.h"
#include "pcmenu.h"
#include "race_mods.h"

LanRace g_lan;

void pc_cheats_lan(bool on, u32 effect);     // pcsettings.cpp

namespace {
const u32 kDatabase = 0x2fc050, kParameters = 0x31a898, kJoystick = 0x2f9530;       // TheFrontendDatabase, TheRaceParameters, the first Joystick
const u32 kPoliceOption = kDatabase + 32;
const u32 kGoOn = 132;                          // the joystick's event at the screens that wait before a race
const u32 kDriverRacer = 2, kDriverTraffic = 3;  // DriverInfo +8: a player's is below them, the police's above
const u32 kFlowBeforeRace = 2;                   // RCSTATE_PRERACE
const uint16_t kCross = 0x4000, kStart = 0x0008;
const int kCrossPressure = 6;
const int kResultsMs = 10000;                   // then the results are left by themselves
// our car's state: at every step of the world, 30 a second; where it stands on the grid, 4 times a second
const int kSayMs = 30, kSayOnGridMs = 250;
const int kStillMs = 300, kWaitSayMs = 250;     // no step of the world this long: it stands still, and the others are told, this often
const int kReadMs = 4000;                       // the race is over for everybody: the words say so for so long, and then we leave it
// tests: the computer drives our car from this race time on
const char *const kComputerDrives = getenv("HP2_NETAUTO");

u32 gp() { return g_pc_ctx->r[28].w[0]; }
u32 coordinator() { return g_pc_ctx ? LW(gp() - 22216) : 0; }           // the race's flow, its state first
void set_float(u32 at, float f) { u32 w; memcpy(&w, &f, 4); SW(at, w); }

bool g_due;                                     // a race of the host's waits for our menus
TellRace g_next;
bool g_quick_race;                              // our own StartQuickRace is being made
bool g_lights;                                  // the host says go
bool g_let_go;                                  // "go on" is to be let go, a frame after it was pressed
bool g_there;                                   // the game was in this race, not only loading it

// the race's list of drivers as it is filled: whose each place in it is
struct Drivers {
    u32 list = 0;
    int slot[14];
    std::vector<int> to_come;                   // the slots, in the order the game makes the racers: its one human first
    int traffic = 0;
    Drivers() { std::fill(std::begin(slot), std::end(slot), -1); }
} g_drivers;

int64_t g_step_at, g_waits_said;                // our world's last step; when we said that we wait
bool g_waits;
int64_t g_say_at;                               // race time, ms: our car's next state
int g_gears = -1;                               // our Player's, at the last step
bool g_computer_drives;

// Cross, pressed for the player: down for three frames, then up for three
struct Finger {
    int frames = 0;
    bool still() const { return frames == 0; }
    void press() { frames = 6; }
    void frame(uint16_t &buttons, uint8_t *pressure)
    {
        if (frames > 3) buttons &= (uint16_t)~kCross, pressure[kCrossPressure] = 0xFF;
        if (frames) frames--;
    }
} g_finger;
}   // namespace

bool lan_race() { return g_lan.state != LAN_AT_MENUS; }
bool lan_race_runs() { return lan_between(LAN_LOADS, LAN_DRIVES); }
bool lan_boost() { return lan_mod(OPT_BOOST); }
bool lan_damage() { return lan_mod(OPT_DAMAGE); }
int lan_photo_effect() { return lan_race() ? kModEffects[mods_effect(g_lan.told.rules.mods)].photo : 0; }
int lan_race_filter() { return lan_race() ? kPhotoFilters[lan_filter((int)g_lan.told.rules.filter)].row : 0; }

void lan_to(LanGame state)
{
    if (g_lan.state == state) return;
    fprintf(stderr, "lan: race %u: our game goes from %d to %d\n", g_lan.told.race, g_lan.state, state);
    g_lan.state = state;
    if (LanClient *client = lan_client()) client->at(state, false);
    if (state == LAN_AT_MENUS) traffic_named(false);
}

std::vector<LanRacingCar> lan_racing_cars(u32 race)
{
    std::vector<LanRacingCar> v;
    for (u32 i = 0, n = race ? std::min<u32>(LW(race + 24), 16) : 0; i < n; i++)            // Race: +24 how many, +1572 its RacingCars
        if (const u32 at = LW(race + 1572 + 4 * i)) v.push_back({at, LW(at), lan_slot_of_car(LW(at))});
    return v;
}

// ---- into it ---------------------------------------------------------------------------------------------------------------------------------------
// As the main menu's Quick Race, with our own words put in as the game makes it: the hooks below
static void load(const TellRace &told)
{
    g_lan = LanRace();
    g_lan.told = told;
    LanRules &rules = g_lan.told.rules;
    rules.mods = lan_mods(rules.mods);
    if (!lan_track((int)rules.tn)) {
        fprintf(stderr, "lan: race %u is on track %u, which is not there: not loaded\n", told.race, rules.tn);
        return;
    }
    u32 slots = 0, bots = 0;
    for (const LanSeat &s : told.seats) {
        if (s.slot < 0 || s.slot >= kLanSeats) continue;
        LanRacer &r = g_lan.racers[s.slot];
        r.in = true, r.bot = s.bot, r.name = s.name, r.car = s.car;
        slots |= 1u << s.slot, bots |= (u32)s.bot << s.slot;
    }
    g_drivers = Drivers();
    g_drivers.to_come.push_back(told.slot);
    for (int s = 0; s < kLanSeats; s++) if (g_lan.racers[s].in && s != told.slot) g_drivers.to_come.push_back(s);
    g_lights = g_let_go = g_there = g_waits = g_computer_drives = false;
    g_say_at = 0, g_gears = -1;
    lan_results_begin(), lan_bots_begin(), lan_cop_begin(), lan_police_begin((int)g_drivers.to_come.size());
    lan_cars_begin(told.slot, slots, bots, told.seed, rules.mods & OPT_TRAFFIC);
    fprintf(stderr, "lan: race %u, %s: slot %d of %zu, the computer's slots %#x, the cops' %#x, track %u%s, %u laps; damage %s, traffic %s, %d police cars, mods: %s\n", told.race, lan_kind_name(rules.kind), told.slot, g_drivers.to_come.size(), bots, told.police, rules.tn,
            rules.rev ? " in reverse" : "", rules.laps, rules.mods & OPT_DAMAGE ? "on" : "off", rules.mods & OPT_TRAFFIC ? "on" : "off", police_cars(rules.mods & OPT_POLICE, rules.kind, (int)g_drivers.to_come.size()), mods_words(rules.mods, (int)rules.filter).c_str());
    lan_to(LAN_LOADS);
    pc_cheats_lan(true, mods_effect(rules.mods));            // before the track is loaded: its look is chosen then
    const u32 police = LW(kPoliceOption);
    SW(kPoliceOption, 0);
    g_quick_race = true;
    pc_call(0x216c18, 0);                                       // StartQuickRace
    g_quick_race = false;
    SW(kPoliceOption, police);
}
void lan_race_menus()
{
    if (!g_due || g_lan.state != LAN_AT_MENUS || pc_racing() || !lan_view().room.in) return;
    g_due = false;
    load(g_next);
}

void lan_pick_track(u32 event)
{
    if (!g_quick_race || !event) return;
    SW(event + 8, g_lan.told.rules.tn), SW(event + 12, g_lan.told.rules.rev);
}

void lan_start_race(Ctx &c, void (*orig)(Ctx &))
{
    lan_lend_options(g_quick_race);
    lan_bots_start(g_quick_race);
    if (g_quick_race) {
        const LanRules &rules = g_lan.told.rules;
        const auto parameter = [](u32 at, u32 value) { SW(kParameters + at, value); };
        parameter(44, rules.laps);
        parameter(48, 1), parameter(52, (u32)g_drivers.to_come.size() - 1);      // one human; the others are computer drivers, whose cars we move
        SB(kParameters + 60, (u8)(g_lan.told.slot + 1));                        // our place on the grid
        lan_police_start(kParameters);
        set_float(kParameters + 16, rules.mods & OPT_TRAFFIC ? 1.0f : 0.0f);    // how dense: any but 0 is the game's six cars
        set_float(kParameters + 20, 0.5f);                                      // how much of it comes against the race: as in the menus' races
        if (rules.kind == LAN_LAP_KNOCKOUT) parameter(32, 3);                   // RaceType: the HUD counts who is still in, the words say who is out
        if (lan_we_are_the_cop()) lan_cop_start(kParameters);
        traffic_named(traffic_playable());
    }
    orig(c);
    lan_options_back();
}

// RaceParameters::AddDriverInfo copies a racer into the race and has their car loaded: before it, the car is made the one that every game of this
// race gives them (lan_choice.h). DriverInfo: +4 the place on the grid, +12 the car's type, +16 four bytes, the second its paint
static void give(u32 info, const LanRide &ride)
{
    SW(info + 12, ride.type);
    SW(info + 16, ride.skin << 8);
}
void HOOK_AddDriverInfo__14RaceParametersR10DriverInfo(Ctx &c, void (*orig)(Ctx &))
{
    const u32 parameters = c.r[4].w[0], info = c.r[5].w[0];
    if (g_lan.state != LAN_LOADS || !info || !parameters) return orig(c);
    const u32 at = LW(parameters + 776), was = LW(info + 12);
    if (LW(info + 8) == kDriverTraffic) {
        if (!(g_lan.told.rules.mods & OPT_TRAFFIC) || g_drivers.traffic >= kTraffic) return;            // it is not in the race
        const int k = g_drivers.traffic++;
        const LanRide ride = lan_traffic_ride(g_lan.told.seed, k, was);
        give(info, ride);
        lan_cars_paint(k, (uint8_t)ride.skin);
        fprintf(stderr, "lan: traffic %d: car %u, skin %u\n", k, ride.type, ride.skin);
    } else if (LW(info + 8) <= kDriverRacer && !g_drivers.to_come.empty()) {
        const int slot = g_drivers.to_come.front();
        g_drivers.to_come.erase(g_drivers.to_come.begin());
        if (at < 14) g_drivers.slot[at] = slot;
        const LanRide ride = g_lan.racers[slot].bot ? lan_bot_ride(slot) : lan_ride(g_lan.told.rules, g_lan.told.seed, slot, g_lan.racers[slot].car, lan_is_cop(slot));
        give(info, ride);
        SB(info + 4, (u8)(slot + 1));                           // (the game would give out the free ones by its own cars, and two could stand in one)
        fprintf(stderr, "lan: slot %d (%s) has car %u, skin %u%s\n", slot, g_lan.racers[slot].name.c_str(), ride.type, ride.skin, ride.chosen ? ", as they chose" : "");
    }
    orig(c);
    g_drivers.list = LW(parameters + 772);
}
int lan_slot_of_driver(u32 driver)
{
    const u32 at = driver - g_drivers.list;
    return lan_race() && g_drivers.list && driver >= g_drivers.list && at < 14 * 24 && at % 24 == 0 ? g_drivers.slot[at / 24] : -1;
}

void lan_race_made(u32 race)
{
    g_lan.object = race;
    if (lan_between(LAN_LOADS, LAN_LOADED) && !lan_cars_found()) lan_cars_find();
    if (lan_be_the_cop() && lan_cars_found()) lan_no_racers(race);
}

// ---- the start -------------------------------------------------------------------------------------------------------------------------------------
// Everybody's screen before the race waits until the host says go: the player's own Enter does nothing there (it is taken out of the frame's queue,
// and off the pad), and then "go on" is pressed for all
void lan_events(int port, u32 queue)
{
    if (port != 0) return;
    const auto go_on = [queue](u32 pressed) {
        const u32 node = pc_call(0x153c20, kJoystick, kGoOn);                   // Joystick::FindEventNode
        if (node) pc_call(0x153a00, queue, 0, kGoOn | pressed << 8, node);      // QueuedJoystickEvents::AddEvent
    };
    if (g_let_go) g_let_go = false, go_on(0);
    if (g_lan.state != LAN_LOADED) return;
    struct Event { u8 what, rest[11]; };
    Event *const first = (Event *)host(queue + 4), *const end = first + std::min<u32>(LW(queue), 256);
    SW(queue, (u32)(std::remove_if(first, end, [](const Event &e) { return e.what == kGoOn; }) - first));
    if (!g_lights || !pc_skip_wanted()) return;
    g_lights = false, g_let_go = true;
    go_on(1);
    g_finger.press();
    lan_cars_go();
    g_lan.lights_at = lan_now();
    g_say_at = 0;
    if (lan_we_are_the_cop()) lan_cop_lights();
    lan_to(LAN_DRIVES);
}

// ---- out of it -------------------------------------------------------------------------------------------------------------------------------------
// The race's flow is told to go to the menus, as the game's own rows do. After the race: its message 10, the End Game Menu's Quit Race. During it: what
// the pause menu's Quit Race does
static void quit(bool after)
{
    const u32 flow = coordinator();
    if (!flow) return;
    fprintf(stderr, "lan: leaving the race%s\n", after ? "" : ", which we have not finished");
    if (after) { pc_call(0x1496d8, flow, 10, 0); return; }                      // RaceCoordinator::PostMessage
    pc_call(0x187800, kDatabase);                                               // FrontendDatabase::TheRaceWasQuit
    pc_call(0x149520, flow, 0);                                                 // RaceCoordinator::ChangeState: none
    pc_call(0x149650, flow, 10, 0);                                             // SendMessage
}

namespace {
// Nobody has to walk through the menus after a race: its results stay 10 s, or until Enter, and then the race is left. What else may be up there goes on
// by itself too, so that who has walked away is back in the lobby with the others
struct WayBack {
    std::string screen;                         // the one that is up, and since when
    int64_t since = 0;
    bool enter = false, gone = false;           // Enter on the results; we have left them
    bool results() const { return screen == "Race Results" || screen == "Be The Cop Results 1P"; }
    bool after() const { return lan_between(LAN_FINISHED, LAN_ALONE) && pc_racing(); }

    void frame(const std::string &now_up)
    {
        const int64_t t = lan_now();
        if (now_up != screen) screen = now_up, since = t;
        if (!pc_racing()) enter = gone = false;
        if (!after()) return;
        if (results()) {
            if (!gone && (enter || t - since >= kResultsMs)) gone = true, quit(true);
        } else if (screen == "End Game Menu" || screen == "Lap Times 1P") {
            if (t - since > 1000) since = t + 3000, quit(true);                 // (its rows: restart it, the lap times, quit)
        } else if (screen == "Points Rewards" || screen == "Best Total Times" || screen == "Best Lap Times") {
            if (t - since >= kResultsMs && g_finger.still()) since = t - kResultsMs + 2000, g_finger.press();
        }
    }
    // the player's own buttons
    void pad(uint16_t &buttons, uint8_t *pressure)
    {
        if (!after()) return;
        const bool pressed = (buttons & (kCross | kStart)) != (kCross | kStart);
        if (results() && pressed) enter = true, buttons |= kCross | kStart, pressure[kCrossPressure] = 0;
        else if (pressed && screen != "End Game Menu") since = lan_now();       // they are at it
    }
    std::string line() const
    {
        if (!after() || !results() || gone) return "";
        return std::string("Back to the ") + (lan_view().room.in ? "lobby" : "menu") + " in " + std::to_string(lan_seconds(since + kResultsMs, lan_now())) + " s, Enter: now";
    }
} g_back;

// The race is over for everybody, or for us, and we have not finished it. Before it has begun: past the screen that waits before it, and out as soon as it
// runs. While we drive: out in a moment, when the words over it are read
struct WayOut {
    bool on = false;
    int tries = 0;
    int64_t from = 0;                           // out from then on; 0: it does not run yet
    int64_t pressed = 0, tried = 0, resumed = 0;
    void frame()
    {
        if (!on || !pc_racing() || lan_me().finish) return;                     // (over the line meanwhile: the results come, and are left by themselves)
        const int64_t t = lan_now();
        if (pc_skip_wanted()) {
            if (g_finger.still() && t - pressed > 800) g_finger.press(), pressed = t;
            from = std::max(from, pressed + 1200);
        } else if (!from || t < from || lan_police_holds_us()) return;          // (a ticket's scene ends first)
        else if (lan_paused()) {                                                // its menu goes first
            if (t - resumed > 1000) resumed = t, pc_call(0x174e00, coordinator(), 1);       // RaceCoordinator::RequestUnPause
        } else if (tries < 3 && t - tried > 4000) tries++, tried = t, quit(false);
    }
} g_way_out;
}   // namespace
std::string lan_going_back() { return g_back.line(); }

static void the_race_is_over()
{
    g_due = false;
    if (!lan_between(LAN_LOADS, LAN_FINISHED)) return;
    if (g_lan.state == LAN_FINISHED) lan_finish_the_bots();
    for (int s = 0; s < kLanSeats; s++) if (s != g_lan.told.slot && !g_lan.racers[s].bot) g_lan.racers[s].left = true, lan_cars_left(s);
    lan_no_time_left();
    if (g_lan.state == LAN_FINISHED) return;                    // nobody to wait for: the results come
    g_way_out = WayOut(), g_way_out.on = true;
    if (g_lan.state == LAN_DRIVES) g_way_out.from = lan_now() + kReadMs;
    lan_to(LAN_ALONE);
}

void lan_race_frame(const std::string &screen)
{
    lan_results_frame(screen);
    if (LanClient *client = lan_client())
        for (LanEvent e; client->next(e);) switch (e.what) {
            case LanEvent::RACE: g_next = e.race, g_due = true; break;
            case LanEvent::LIGHTS: g_lights = true; break;
            case LanEvent::STOP: the_race_is_over(); break;
            }
    if (!lan_race()) return;
    // who has left
    for (int s = 0; s < kLanSeats; s++) {
        LanRacer &r = g_lan.racers[s];
        if (!r.in || r.left || s == g_lan.told.slot || g_due || !(lan_view().left >> s & 1)) continue;        // (due: that is the next race's)
        r.left = true;
        lan_cars_left(s);
        fprintf(stderr, "lan: slot %d left\n", s);
        if (lan_between(LAN_DRIVES, LAN_FINISHED) && !r.gone) lan_news(lan_racer_name(s) + "\x03" "left the race");
    }
    if (g_lan.state == LAN_LOADS && pc_racing() && pc_skip_wanted()) {
        if (!lan_cars_found()) lan_cars_find();
        g_say_at = 0;
        lan_to(LAN_LOADED);
    }
    // our game stands still (it loads something, or its window is dragged; the pause menu does not stop it): the others keep our car where it is, not the
    // computer's
    const int64_t t = lan_now();
    if (lan_between(LAN_DRIVES, LAN_FINISHED) && t - g_step_at > kStillMs && t - g_waits_said > kWaitSayMs) {
        const uint8_t m[2] = {MSG_HOLD, (uint8_t)g_lan.told.seed};
        lan_say(m, sizeof m);
        g_waits_said = t;
        if (!g_waits) g_waits = true, fprintf(stderr, "lan: our game stands still: our car waits on the others' screens\n");
    }
    g_way_out.frame();
    g_back.frame(screen);
    if (pc_racing()) g_there = true;
    else if (g_there) {
        if (lan_race_runs() && lan_the_last_player()) lan_finish_the_bots();
        if (LanClient *client = lan_client(); client && lan_race_runs()) client->done(lan_me().finish, lan_me().progress, !lan_me().finish);
        lan_cars_end(), lan_results_end(), lan_police_end();
        g_way_out = WayOut();
        lan_to(LAN_AT_MENUS);
        lan_race_over();
    }
}

void lan_race_pad(const std::string &, uint16_t &buttons, uint8_t *pressure)
{
    if (g_lan.state == LAN_LOADED && pc_racing()) buttons |= kCross | kStart, pressure[kCrossPressure] = 0;
    // a screen before the lights that is still up after "go on"
    // (in Be the Cop's the button does nothing there: its flow is told what the button tells it, below)
    if (g_lan.state == LAN_DRIVES && g_finger.still() && lan_race_ms() < 20000 && pc_skip_wanted()) {
        static int64_t last;
        if (const int64_t t = lan_now(); t - last > 600) last = t, lan_we_are_the_cop() && LW(coordinator()) == kFlowBeforeRace ? (void)pc_call(0x1496d8, coordinator(), 4, 0) : g_finger.press();
    }
    g_back.pad(buttons, pressure);
    g_finger.frame(buttons, pressure);
}

// ---- the world's step ------------------------------------------------------------------------------------------------------------------------------
static void hear_the_others()
{
    LanClient *client = lan_client();
    for (LanCarSaid said; client && client->next(said);) {
        const std::string &s = said.message;
        const int from = (uint8_t)s[0];
        const uint8_t *m = (const uint8_t *)s.data() + 1;
        size_t n = s.size() - 1;
        if (n < 2 || from >= kLanSeats || !g_lan.racers[from].in || m[1] != (uint8_t)g_lan.told.seed) continue;         // (of the race before)
        int of = from;                          // whom it is about: who says it, or one of the computer's racers
        if (lan_of_bot(m, n)) {
            of = m[2], m += kLanBotHead, n -= kLanBotHead;
            if (of >= kLanSeats || !g_lan.racers[of].bot) continue;
        }
        if (m[0] == MSG_STATE) lan_cars_state(of, from, m, n, said.at);
        else if (m[0] == MSG_CARS) lan_cars_traffic(from, m, n, said.at);
        else if (m[0] == MSG_POLICE) lan_police_came(from, m, n, said.at);
        else if (m[0] == MSG_HOLD) lan_cars_wait(from);
        else if (m[0] == MSG_LAPS) lan_laps_came(of, m, n);
        else if (m[0] == MSG_COP && lan_is_cop(from)) lan_cop_came(from, m, n);
        else if (u32 said_so[2]; m[0] == MSG_FINISH && n >= kFinishBytes) memcpy(said_so, m + 2, 8), lan_finish_came(of, said_so[0], said_so[1]);
    }
}

void lan_step_before(Ctx &c)
{
    if (!lan_between(LAN_LOADED, LAN_ALONE)) return;
    g_pc_ctx = &c;
    lan_cars_begins();
    lan_bots_step();
    hear_the_others();
    lan_cars_before(c.f[12].f);
}

// the gears, changed in the pause menu's options: kept for the next races
static void keep_the_gears()
{
    const u32 car = pc_player_car(), player = car ? LW(car + 24) : 0;
    if (!player || g_lan.state != LAN_DRIVES) return;
    const int now = LB(player + 35);
    if (g_gears >= 0 && now != g_gears && now <= 2) g_cfg.online_gears = now, pc_config_save();
    g_gears = now;
}

void lan_step_after(Ctx &c)
{
    if (!lan_between(LAN_LOADED, LAN_ALONE)) return;
    g_pc_ctx = &c;
    g_step_at = lan_now();
    if (g_waits) g_waits = false, fprintf(stderr, "lan: our car goes on\n");
    const bool gone = lan_cars_gone();
    const int64_t t = gone ? (int64_t)std::max(0.0f, lan_race_ms()) : g_step_at;
    if (g_lan.state != LAN_ALONE && t >= g_say_at) lan_cars_say(), g_say_at = t + (gone ? kSayMs : kSayOnGridMs);
    if (kComputerDrives && !g_computer_drives && g_lan.state == LAN_DRIVES && t >= (int64_t)atof(kComputerDrives)) g_computer_drives = true, lan_car_drives(pc_player_car(), true);
    lan_cars_after();
    lan_results_step();
    if (gone) lan_cop_step(lan_race_ms()), lan_police_step();
    keep_the_gears();
    lan_cars_log();
}

bool lan_record_counts() { return !lan_we_are_the_cop(); }
