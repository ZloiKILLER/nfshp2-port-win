// The end of a LAN race: whose finish starts the time that the others have, who is knocked out, the words on the line, who is waited for, the places and
// the times as every player's own game has them, and the players' names wherever the game prints a racer's. Each game says only of its own player how
// the race ended for them, and the one that drives the computer's racers says it of those.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <tuple>

#include "hw.h"
#include "lan_cars.h"
#include "lan_finish.h"
#include "lan_hub.h"
#include "lan_race.h"
#include "pcmenu.h"

namespace {
const float kToFinishMs = 30000;                // the first is over the line: so long the others have
const float kWaitMs = kToFinishMs + 10000;      // and so long we wait for them at the most (their games end their race by themselves)
const float kAgainMs = 1000;                    // our finish is said again and again: one message lost would cost the others their time
const float kLapsAgainMs = 2000;                // and our laps, in a Lap Knockout
const u32 kRaceType = 0x31a898 + 32, kSeriesKnockout = 4;       // TheRaceParameters
u32 gp() { return g_pc_ctx->r[28].w[0]; }
u32 the_race() { return LW(gp() - 22272); }

// ---- ours to print from ------------------------------------------------------------------------------------------------------------------------
// The game's memory in a race is the race's, and must be as it was when the race is unloaded: this is taken once, as the menus are made.
const u32 kNameRoom = 32, kTextRoom = 100 + kNameRoom;          // a text object of the game's and the letters in it
const char *const kWords[] = {"%s", "Time up!", "Time up", "Left", "-", "Out", "Arrested", "Racing"};
enum Word { AS_IT_IS, TIME_IS_UP, TIME_UP, LEFT_IT, NO_PLACE, IS_OUT, ARRESTED, RACING, WORDS };
const char kQuestion[] = "You host this race: if you quit, it is over for everybody. Quit?";
struct Prints {
    u32 names = 0, texts = 0, word[WORDS] = {}, question = 0;
    void make()
    {
        names = pc_alloc(kLanSeats * (kNameRoom + kTextRoom) + WORDS * 16 + sizeof kQuestion);
        texts = names + kLanSeats * kNameRoom;
        for (u32 i = 0; i < WORDS; i++) strcpy((char *)host(word[i] = texts + kLanSeats * kTextRoom + 16 * i), kWords[i]);
        strcpy((char *)host(question = texts + kLanSeats * kTextRoom + 16 * WORDS), kQuestion);
    }
    u32 name(int slot) const
    {
        const std::string &s = g_lan.racers[slot].name;
        if (!names || s.empty()) return 0;
        const u32 at = names + (u32)slot * kNameRoom;
        snprintf((char *)host(at), kNameRoom, "%s", s.c_str());
        return at;
    }
} g_prints;

struct Finish {
    float until = 0;                            // race time, ms; 0: nobody is over the line yet
    int first = -1;                             // whose finish began it
    float say_at = 0;                           // ours again
    u32 held = 0;                               // the race's flow, whose end waits for the others
    float held_since = 0;
    bool go = false;                            // it is let go now
    // the words on the line: which place they say, and till when they may be written anew
    u32 player = 0;
    int place = 0;
    float words_until = 0;
    float unpause_at = 0;
    float laps_at = 0;                          // our laps are said again
    float bots_at = 0;                          // and how the race ended for the computer's racers
    float step = 0;                             // the time of the last step,
    u32 ticks = 0;                              // and the game's own of the race then, what our clock has missed in it
    bool by_us = false;                         // Race::FinishCar is called by our word
} g_end;

u32 g_our_name;                                 // where the game keeps the name of our Player, the profile's: what prints it gets ours

bool over_for_us() { return lan_me().finish != 0; }                 // however it ended
bool out_of_time() { return lan_me().finish == kTimeRanOut; }
void set_ticks(u32 racing_car, u32 ticks) { SW(racing_car + 180, ticks); }

// A computer that cannot keep up, or that stood still for a moment, has a race clock that stood still too (no frame counts for longer than a step):
// its player is behind on every screen, and would be first by the clock. What it has missed since the start, ms. (On a computer that keeps up too, half
// a millisecond a second. All of it counts: with a limit under which it is nought, two who come in together would be parted by the limit.)
float missed_ms()
{
    if (!lan_cars_gone()) return 0;
    const float missed = (float)(lan_now() - g_lan.lights_at) - lan_race_ms();
    return std::max(missed, 0.0f);
}

// RacingCar: +9 the laps it has made, +18 how it finished, +32 how far it has come, in laps, +36 when it last crossed each of the track's lines, +180
// its time
u32 progress_of(u32 racing_car)
{
    float laps;
    const u32 word = LW(racing_car + 32);
    memcpy(&laps, &word, 4);
    return laps > 0 && laps < 1000 ? (u32)(laps * 1000) : 0;
}
u32 our_racing_car()
{
    for (const LanRacingCar &r : lan_racing_cars(g_lan.object)) if (r.slot == g_lan.told.slot) return r.at;
    return 0;
}
u32 race_ticks() { return LW(g_lan.object + 16) + (u32)(missed_ms() * 4); }             // Race: +12 when it began, +16 its time
void say_the_end(int slot)
{
    const LanRacer &r = g_lan.racers[slot];
    uint8_t m[kFinishBytes] = {MSG_FINISH, (uint8_t)g_lan.told.seed};
    memcpy(m + 2, &r.finish, 4), memcpy(m + 6, &r.progress, 4);
    lan_say_of(slot, m, sizeof m);
}
void say_finish(u32 finish)
{
    LanRacer &us = lan_me();
    if (const u32 r = us.finish ? 0 : our_racing_car()) us.progress = progress_of(r);
    us.finish = finish;
    say_the_end(g_lan.told.slot);
    g_end.say_at = lan_race_ms() + kAgainMs;
}
// Our own race is over, and the host is told. The others' may go on
void we_are_done()
{
    if (g_lan.state != LAN_DRIVES) return;
    if (lan_the_last_player()) lan_finish_the_bots();
    if (LanClient *client = lan_client()) client->done(lan_me().finish, lan_me().progress, false);
    lan_to(LAN_FINISHED);
}
// As we cross the line, not as the game ends the race, seconds later: the others' time starts with it
void look_at_the_line()
{
    const u32 r = over_for_us() ? 0 : our_racing_car();
    if (!r || !LH(r + 18)) return;
    const float missed = missed_ms();
    if (missed > 100) fprintf(stderr, "lan: our clock has missed %.2f s of the race: our time has them\n", missed / 1000);
    set_ticks(r, LW(r + 180) + (u32)(missed * 4));
    say_finish(LW(r + 180));
    fprintf(stderr, "lan: our finish: %.2f s\n", lan_me().finish / 4000.0);
}
// The computer's that our game drives. As the police we have no laps to count (Be the Cop): they are home by how far they came
void look_at_the_bots()
{
    if (!g_lan.object) return;
    g_end.step = lan_race_ms(), g_end.ticks = race_ticks();
    for (const LanRacingCar &r : lan_racing_cars(g_lan.object)) {
        if (r.slot < 0 || !lan_our_bot(r.slot) || !g_lan.racers[r.slot].racing()) continue;
        const u32 progress = g_lan.racers[r.slot].progress = progress_of(r.at);
        if (LH(r.at + 18)) lan_bot_done(r.slot, std::max(LW(r.at + 180) + (u32)(missed_ms() * 4), 1u), progress);
        else if (lan_we_are_the_cop() && progress >= g_lan.told.rules.laps * 1000) lan_bot_done(r.slot, std::max(g_end.ticks, 1u), progress);
    }
}
// Ours are on the road, and no player is any more
bool the_bots_are_alone()
{
    bool ours = false;
    for (int s = 0; s < kLanSeats; s++) {
        if (!g_lan.racers[s].racing()) continue;
        if (!g_lan.racers[s].bot) return false;
        ours |= lan_our_bot(s);
    }
    return ours;
}

int still_racing()
{
    int n = 0;
    for (const LanRacingCar &r : lan_racing_cars(g_lan.object))
        n += r.slot >= 0 && r.slot != g_lan.told.slot && g_lan.racers[r.slot].racing();
    return n;
}
bool left_unfinished(int slot) { return slot != g_lan.told.slot && g_lan.racers[slot].left && !g_lan.racers[slot].home(); }

int place_on_the_line(u32 racing_car)
{
    u32 all[kLanSeats];
    for (int s = 0; s < kLanSeats; s++) all[s] = lan_car(s) ? g_lan.racers[s].finish : 0;
    return finish_place(all, kLanSeats, g_lan.told.slot, over_for_us() ? lan_me().finish : LW(racing_car + 180) + (u32)(missed_ms() * 4));
}
u32 racing_car_of(u32 player)                   // if it is ours. Player +4: its Car; Car +28: its RacingCar
{
    const u32 car = player ? LW(player + 4) : 0;
    return car && car == pc_player_car() ? LW(car + 28) : 0;
}

// Out of time: the car is taken out of the race as an arrest takes one out
void time_is_up()
{
    fprintf(stderr, "lan: our time to finish is up\n");
    lan_we_are_out(kTimeRanOut, FINISH_KNOCKED_OUT);
    lan_news("Time is up: the race is over");
}
void watch_the_time(float now)
{
    if (!g_end.until) {
        bool home[kLanSeats];
        for (int s = 0; s < kLanSeats; s++) home[s] = lan_car(s) && !g_lan.racers[s].bot && g_lan.racers[s].home();       // (the computer's hurry nobody)
        g_end.first = first_over(home, kLanSeats, g_lan.told.slot);
        if (g_end.first < 0) return;
        g_end.until = now + kToFinishMs;
        fprintf(stderr, "lan: slot %d is the first over the line: the others have %.0f s\n", g_end.first, kToFinishMs / 1000);
    }
    if (now < g_end.until) return;
    for (int s = 0; s < kLanSeats; s++) if (lan_our_bot(s) && g_lan.racers[s].racing() && !lan_police_holds(s)) lan_bot_done(s, kTimeRanOut, g_lan.racers[s].progress);
    if (g_lan.state == LAN_DRIVES && !over_for_us() && !lan_police_holds_us()) time_is_up();        // (the ticket's scene ends first)
}

// ---- Lap Knockout: each lap the last one is out (lan_kinds.h) ------------------------------------------------------------------------------------
// of ours, and of the computer's that our game drives
void watch_the_laps(float now)
{
    const u32 race = g_lan.object;
    const bool again = now >= g_end.laps_at;
    std::vector<int> ours;
    for (const LanRacingCar &r : lan_racing_cars(race)) {
        if (r.slot < 0 || !(r.slot == g_lan.told.slot || lan_our_bot(r.slot)) || !g_lan.racers[r.slot].racing()) continue;
        ours.push_back(r.slot);
        std::vector<float> &laps = g_lan.racers[r.slot].laps;
        const size_t made = std::clamp((int)(s8)LB(r.at + 9), 0, (int)kMostLapsSaid);
        const bool fresh = made > laps.size();
        while (laps.size() < made) {
            const u32 line = LB(race + 1619) < 25 ? LB(race + 1619) : 0;                    // Race: +1619 which line is the finish
            const float at = (float)(int)(LW(r.at + 36 + 4 * line) - LW(race + 12)) / 4 + missed_ms();
            laps.push_back(std::max(at, laps.empty() ? 1.0f : laps.back() + 1));
            fprintf(stderr, "lan: slot %d, ours, ends lap %zu at %.2f s\n", r.slot, laps.size(), laps.back() / 1000);
        }
        if (laps.empty() || !(fresh || again)) continue;
        uint8_t m[3 + 4 * kMostLapsSaid] = {MSG_LAPS, (uint8_t)g_lan.told.seed, (uint8_t)laps.size()};
        memcpy(m + 3, laps.data(), 4 * laps.size());
        lan_say_of(r.slot, m, 3 + 4 * laps.size());
    }
    if (again) g_end.laps_at = now + kLapsAgainMs;
    std::vector<std::vector<float>> all;
    u32 began = 0;
    for (const LanRacer &p : g_lan.racers) all.push_back(p.laps), began += p.in;
    for (const int slot : ours) {
        if (lan_police_holds(slot)) continue;
        const u32 lap = lan_lap_we_are_out(all, (size_t)slot, began, (float)race_ticks() / 4);
        if (!lap) continue;
        fprintf(stderr, "lan: slot %d, ours, is the last in lap %u: out\n", slot, lap);
        if (slot == g_lan.told.slot) lan_we_are_out(kKnockedOut, FINISH_KNOCKED_OUT);
        else lan_bot_done(slot, kKnockedOut, g_lan.racers[slot].progress);
    }
    if (began < 2 || over_for_us() || lan_police_holds_us()) return;
    for (int s = 0; s < kLanSeats; s++) if (s != g_lan.told.slot && g_lan.racers[s].racing()) return;
    fprintf(stderr, "lan: nobody else is in: the race is ours\n");
    lan_finish_car(pc_player_car(), 1, false, FINISH_NORMAL);
}
}   // namespace

std::string lan_racer_name(int slot)
{
    const std::string &s = g_lan.racers[slot].name;
    return s.empty() ? "A player" : s;
}
// "Do you really want to quit the Race?", and "the Pursuit?" of Be the Cop (PauseMenu::MaybeQuit): the host is told what it means while others race on
uint32_t lan_quit_question(int id)
{
    const bool asked = (id == 0x38272 || id == 0x38282) && g_lan.state == LAN_DRIVES && lan_view().room.hosts;
    return asked ? g_prints.question : 0;
}
// place: 0 the game's own reckoning, -1 none
void lan_finish_car(u32 car, u32 place, bool blink, u32 reason)
{
    if (!the_race() || !car) return;
    g_end.by_us = true;
    pc_call(0x149250, the_race(), car, place, blink, reason);
    g_end.by_us = false;
}
static void tell_of_a_bot(int slot)
{
    say_the_end(slot);
    if (LanClient *client = lan_client()) client->bot_done(slot, g_lan.racers[slot].finish, g_lan.racers[slot].progress);
}
void lan_bot_done(int slot, u32 finish, u32 progress)
{
    if (g_lan.racers[slot].finish) return;
    lan_finish_came(slot, finish, progress);
    tell_of_a_bot(slot);
}
void lan_bot_arrested(int slot)
{
    LanRacer &r = g_lan.racers[slot];
    for (const LanRacingCar &c : lan_racing_cars(g_lan.object)) if (c.slot == slot) r.progress = progress_of(c.at);
    r.finish = kArrested;
    tell_of_a_bot(slot);
}
// The game guesses the times of those who are still on the road as the player's race ends, and so do we: as fast as they came up to now. Every game has them from
// here, and so the same. In a Lap Knockout only one of them can get home
void lan_finish_the_bots()
{
    int best = -1;
    for (int s = 0; s < kLanSeats; s++)
        if (const LanRacer &r = g_lan.racers[s]; r.bot && r.racing() && (best < 0 || r.progress > g_lan.racers[best].progress)) best = s;
    if (best < 0) return;
    const double now = g_end.ticks, limit = g_end.until ? now + std::max(g_end.until - g_end.step, 0.0f) * 4 : 4000.0 * 3600;
    for (int s = 0; s < kLanSeats; s++) {
        const LanRacer &r = g_lan.racers[s];
        if (!r.bot || !r.racing()) continue;
        const double all = r.progress ? std::max(now * g_lan.told.rules.laps * 1000 / r.progress, now + 4) : limit + 1;
        lan_bot_done(s, lan_kind() == LAN_LAP_KNOCKOUT && s != best ? kKnockedOut : all > limit ? kTimeRanOut : (u32)all, r.progress);
    }
}
// The place of who is out now: behind everybody who is not
static u32 place_out(int slot)
{
    u32 place = 1;
    for (int s = 0; s < kLanSeats; s++) if (const LanRacer &p = g_lan.racers[s]; s != slot && !lan_is_cop(s)) place += p.racing() || p.home();
    return place;
}
void lan_we_are_out(u32 finish, u32 reason)
{
    if (over_for_us()) return;
    say_finish(finish);
    we_are_done();
    lan_finish_car(pc_player_car(), finish == kTimeRanOut ? 0xFFFFFFFFu : place_out(g_lan.told.slot), false, reason);
}
void lan_vanish(int slot, u32 reason)
{
    LanRacer &r = g_lan.racers[slot];
    const u32 car = lan_car(slot);
    if (r.gone || slot == g_lan.told.slot || !car || !pc_racing()) return;
    r.gone = true;
    fprintf(stderr, "lan: slot %d is off the road\n", slot);
    if (lan_we_are_the_cop()) lan_cop_lets_go(car);
    if (lan_is_cop(slot)) pc_call(0x1330e0, car);                                           // Car::BlinkBlinkPoof (it is no racer: lan_no_racers)
    else lan_finish_car(car, reason == FINISH_KNOCKED_OUT || reason == FINISH_ARRESTED ? place_out(slot) : 0xFFFFFFFFu, true, reason);
    lan_cars_out(slot);
}
// Race::FinishCar. In a Lap Knockout the game would take cars out by the places they have in our world: only who is in the car can say that. In a race
// with police it is told of our arrest, and the others by us. And in Be the Cop the police's race ends in it, by the game's own rules
void HOOK_FinishCar__4Raceiib17eRaceFinishReason(Ctx &c, void (*orig)(Ctx &))
{
    const u32 race = c.r[4].w[0], at = c.r[5].w[0], reason = c.r[8].w[0];
    if (lan_race() && reason == FINISH_KNOCKED_OUT && !g_end.by_us) return;
    const u32 r = at < 8 ? LW(race + 1572 + 4 * at) : 0, car = r ? LW(r) : 0;
    if (lan_police() && reason == FINISH_ARRESTED && !g_end.by_us) {
        const int slot = lan_slot_of_car(car);
        g_pc_ctx = &c;
        fprintf(stderr, "lan: our police has arrested slot %d\n", slot);
        if (slot == g_lan.told.slot) lan_we_are_out(kArrested, FINISH_ARRESTED);
        else if (slot >= 0 && lan_our_bot(slot)) lan_bot_done(slot, kArrested, progress_of(r));
        return;
    }
    orig(c);
    if (!lan_we_are_the_cop() || over_for_us() || (reason != FINISH_COP_WON && reason != FINISH_COP_LOST) || !car || car != pc_player_car()) return;
    g_pc_ctx = &c;
    fprintf(stderr, "lan: the police's race is over: %s\n", reason == FINISH_COP_WON ? "everybody is arrested" : "somebody got away");
    say_finish(kCopIsDone);
    we_are_done();
}
void lan_no_time_left() { g_end.until = 0; }
std::string lan_time_left()
{
    if (!g_end.until || !lan_between(LAN_DRIVES, LAN_FINISHED)) return "";
    const std::string left = std::to_string(std::max(0, (int)std::ceil((g_end.until - lan_race_ms()) / 1000))) + " s";
    if (g_lan.state == LAN_DRIVES && !over_for_us()) return lan_racer_name(g_end.first) + "\x03" "finished: " + left + " left";
    return left != "0 s" && still_racing() && (lan_me().home() || out_of_time()) ? "Waiting for the others: " + left : "";
}

void lan_finish_came(int slot, u32 finish, u32 progress)
{
    LanRacer &r = g_lan.racers[slot];
    if (!finish || slot == g_lan.told.slot) return;
    const bool said = r.finish != 0;
    if (said && r.bot) return;                  // (as the host's game has it: two may have driven it)
    r.finish = finish, r.progress = progress;
    if (said) return;
    const auto news = [&](const char *what) { if (lan_between(LAN_DRIVES, LAN_FINISHED)) lan_news(lan_racer_name(slot) + "\x03" + what); };
    if (lan_home(finish)) {
        fprintf(stderr, "lan: slot %d is over the line: %.2f s\n", slot, finish / 4000.0);
        if (lan_we_are_the_cop()) news("got away"), lan_vanish(slot, FINISH_NORMAL);
        return;
    }
    fprintf(stderr, "lan: slot %d: the race is over for them: %s\n", slot, finish == kTimeRanOut ? "out of time" : finish == kKnockedOut ? "knocked out" : finish == kArrested ? "arrested" : "the police");
    if (finish == kKnockedOut) news("is out"), lan_vanish(slot, FINISH_KNOCKED_OUT);
    else if (finish == kArrested) {
        if (lan_we_are_the_cop()) lan_cop_arrest_by_the_other();
        news("is arrested"), lan_vanish(slot, FINISH_ARRESTED);
    } else if (finish == kCopIsDone) {
        bool other = lan_we_are_the_cop();      // their time is one: it is said once, and to the racers
        for (int s = 0; s < kLanSeats; s++) other |= s != slot && g_lan.racers[s].finish == kCopIsDone;
        if (lan_me().racing() && !other) news("ran out of time");
        lan_vanish(slot, FINISH_NORMAL);
    }
    else if (lan_we_are_the_cop()) lan_vanish(slot, FINISH_NORMAL);
}
void lan_laps_came(int slot, const uint8_t *m, size_t n)
{
    std::vector<float> &laps = g_lan.racers[slot].laps;
    const size_t count = n > 3 ? m[2] : 0;
    if (slot == g_lan.told.slot || count <= laps.size() || n < 3 + 4 * count) return;
    laps.resize(count);
    memcpy(laps.data(), m + 3, 4 * count);
    fprintf(stderr, "lan: slot %d has ended lap %zu at %.2f s\n", slot, count, laps.back() / 1000);
}

void lan_results_memory() { g_prints.make(); }
void lan_results_begin() { g_end = Finish(), g_our_name = 0; }
void lan_results_end() { g_end = Finish(), g_our_name = 0; }

// RaceCoordinator::TheRaceHasFinished: our car is over the line, and the game would end the race with times of its own for the others. It is told so
// when they are all home, by their own games' word, or when we have waited long enough; the computer drives our car meanwhile. Who is out of it
// waits for nobody
void HOOK_TheRaceHasFinished__15RaceCoordinator(Ctx &c, void (*orig)(Ctx &))
{
    if (lan_race()) look_at_the_line();
    if (lan_between(LAN_DRIVES, LAN_FINISHED) && lan_cars_gone()) {
        look_at_the_bots();
        if (the_bots_are_alone()) lan_finish_the_bots();
    }
    if (g_end.go || !lan_between(LAN_DRIVES, LAN_FINISHED) || !lan_cars_gone() || !still_racing() || !(lan_me().home() || out_of_time())) {
        if (lan_race()) we_are_done();
        g_end.held = 0;                         // (one end is enough: a second writes the results anew, and with other times)
        return orig(c);
    }
    if (!g_end.held) g_end.held_since = lan_race_ms(), fprintf(stderr, "lan: the race's end waits for %d more\n", still_racing());
    g_end.held = c.r[4].w[0];
}

void lan_results_step()
{
    const u32 car = pc_player_car();
    g_our_name = car && LW(car + 24) && lan_cars_found() ? LW(car + 24) + 52 : 0;           // (Player +52)
    if (!lan_cars_gone()) return;
    const float now = lan_race_ms();
    look_at_the_bots();
    if (lan_between(LAN_DRIVES, LAN_FINISHED) && the_bots_are_alone()) lan_finish_the_bots();
    // the race's end that is held goes on, too when the race is over for everybody: nobody is waited for then
    if (g_end.held && (!still_racing() || now - g_end.held_since > kWaitMs)) {
        const u32 flow = g_end.held;
        fprintf(stderr, "lan: the race's end goes on, %d are still out there\n", still_racing());
        g_end.held = 0, g_end.go = true;
        pc_call(0x14bce0, flow);                                                            // TheRaceHasFinished
        g_end.go = false;
    }
    if (!lan_between(LAN_DRIVES, LAN_FINISHED)) return;
    // who has left: in an ordinary race the computer drives their car on, but nobody is arrested in place of another, or knocked out
    if (lan_kind() == LAN_LAP_KNOCKOUT || lan_be_the_cop())
        for (int s = 0; s < kLanSeats; s++) if (g_lan.racers[s].in && g_lan.racers[s].left) lan_vanish(s, lan_be_the_cop() ? FINISH_NORMAL : FINISH_KNOCKED_OUT);
    if (lan_kind() == LAN_LAP_KNOCKOUT) watch_the_laps(now);
    if (g_lan.state == LAN_DRIVES) look_at_the_line();
    if (!lan_we_are_the_cop()) watch_the_time(now);
    if (over_for_us() && now >= g_end.say_at) say_finish(lan_me().finish);
    if (now >= g_end.bots_at) {
        g_end.bots_at = now + kAgainMs;
        for (int s = 0; s < kLanSeats; s++) if (lan_our_bot(s) && g_lan.racers[s].finish) say_the_end(s);
    }
    // two over the line at once: the other's time comes after our words are written, and may be the earlier one
    if (g_end.player && now < g_end.words_until)
        if (const u32 r = racing_car_of(g_end.player); r && lan_me().home() && place_on_the_line(r) != g_end.place) pc_call(0x181558, g_end.player);       // Player::FillInRaceOverMessages
    // The game's flow looks for the end of the race only while it is not paused, and ours may end under the pause menu
    if (over_for_us() && lan_paused() && now >= g_end.unpause_at) {
        g_end.unpause_at = now + 1000;
        pc_call(0x174e00, LW(gp() - 22216), 1);                                             // RaceCoordinator::RequestUnPause
    }
}

// Race::SimulateRaceFinish: the game's guesses for who is not home. The players' own times go in, and everybody is put in the same order in every game,
// the host's too (lan_order). Where we are out before the others are done, those come first, as they are on the road now
void HOOK_SimulateRaceFinish__4Race(Ctx &c, void (*orig)(Ctx &))
{
    const u32 race = c.r[4].w[0];
    orig(c);
    if (!race || !lan_between(LAN_DRIVES, LAN_ALONE)) return;
    std::vector<std::tuple<int, std::tuple<int, u32, u32>, int, LanRacingCar>> order;    // (two with one and the same time: by the slot)
    for (const LanRacingCar &r : lan_racing_cars(race)) {
        LanOutcome o;
        if (r.slot >= 0) {
            const LanRacer &p = g_lan.racers[r.slot];
            if (p.home() && r.slot != g_lan.told.slot) set_ticks(r.at, p.finish);
            o.finish = p.finish, o.left = p.left, o.progress = p.finish ? p.progress : progress_of(r.at);
        } else o.left = true;
        order.emplace_back(lan_home(o.finish) ? 0 : !o.finish && !o.left ? 1 : 2, lan_order(o), r.slot, r);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return std::tie(std::get<0>(a), std::get<1>(a), std::get<2>(a)) < std::tie(std::get<0>(b), std::get<1>(b), std::get<2>(b)); });
    std::string says;
    for (size_t i = 0; i < order.size(); i++) {
        const LanRacingCar &r = std::get<3>(order[i]);
        SB(r.at + 12, (u8)(i + 1));                                                         // RacingCar: its place
        char s[48];
        snprintf(s, sizeof s, " %zu: slot %d %.2f%s", i + 1, r.slot, LW(r.at + 180) / 4000.0, std::get<0>(order[i]) == 0 ? "" : std::get<0>(order[i]) == 1 ? " still racing" : " out");
        says += s;
    }
    pc_call(0x148218, race);                                                                // Race::SortRacingCarsByLeadership
    fprintf(stderr, "lan: places:%s\n", says.c_str());
}

// ---- the words on the line ---------------------------------------------------------------------------------------------------------------------------
// "You finished in 3rd place!", and the voice that says it. The game counts each car that is over the line in its own world, those of who left among
// them, and has no place for one whose time is up. Its own order of the cars goes back afterwards
bool lan_finish_words(Ctx &c, void (*orig)(Ctx &))
{
    const u32 player = c.r[4].w[0], r = lan_between(LAN_DRIVES, LAN_ALONE) && lan_cars_gone() ? racing_car_of(player) : 0;
    if (!r) return false;
    g_pc_ctx = &c;
    if (lan_we_are_the_cop() || lan_me().finish == kKnockedOut || lan_me().finish == kArrested) return orig(c), true;           // the game has its words for these
    if (out_of_time()) {
        pc_call(0x144ba0, LW(player + 772), 0xC707E093u, g_prints.word[TIME_IS_UP]);       // RenderTextIntoGroup, the HUD's own place for them
        return true;
    }
    const int place = place_on_the_line(r);
    const u8 in_words = LB(r + 12), in_voice = LB(r + 10);
    SB(r + 12, (u8)place);
    // the races of a Knockout are ordinary ones to the game, but for these words: "qualified", or out
    const u32 type = LW(kRaceType);
    if (lan_kind() == LAN_KNOCKOUT) SW(kRaceType, kSeriesKnockout);
    orig(c);
    SW(kRaceType, type);
    SB(r + 10, (u8)place);
    pc_call(0x206ab8, LW(player + 4), LH(r + 18));                                          // RaceFinishedSpeech: once a race, whoever asks
    SB(r + 12, in_words), SB(r + 10, in_voice);
    if (g_end.player != player) g_end.player = player, g_end.words_until = lan_race_ms() + 3000;
    g_end.place = place;
    fprintf(stderr, "lan: the words at the finish say place %d\n", place);
    return true;
}

// The race's list of rivals, as Player::RenderHud has just written it: "Left" or "Out" where it has the gap to the car of who is so. Player: +768 what is shown,
// +1300 and +1332 the rows' gaps and places
void lan_leaderboard(u32 player, bool names)
{
    if (names || g_lan.state != LAN_DRIVES || !(LW(player + 768) & 0x800000) || !the_race()) return;
    const std::vector<LanRacingCar> cars = lan_racing_cars(the_race());
    for (u32 row = 0; row < 4; row++) {
        const u32 gap = LW(player + 1300 + 4 * row), place = LW(player + 1332 + 4 * row);
        const size_t at = gap && place ? (size_t)LB(place + 100) - '1' : cars.size();       // (the text object's first letter)
        if (at >= cars.size() || cars[at].slot < 0) continue;
        const u32 finish = g_lan.racers[cars[at].slot].finish;
        const bool out = finish == kKnockedOut || finish == kArrested;
        if (!out && !left_unfinished(cars[at].slot)) continue;
        pc_call(0x140e20, gap, g_prints.word[out ? IS_OUT : LEFT_IT]);                      // FlailerTextChunk::SetString
        SW(gap + 88, LW(gap + 88) & ~64u);                                                  // (letters, not figures of one width)
    }
}

// ---- names -------------------------------------------------------------------------------------------------------------------------------------------
// The game asks a racer's DriverInfo: the grid and the race's list before there are cars, the results after. Our own is a profile's too, 7 letters,
// which the HUD prints straight from our Player
void HOOK_GetName__10DriverInfo(Ctx &c, void (*orig)(Ctx &))
{
    const u32 driver = c.r[4].w[0];
    int slot = -1;
    if (lan_race()) {
        slot = lan_slot_of_driver(driver);
        for (int s = 0; slot < 0 && s < kLanSeats; s++) if (const u32 car = lan_car(s); car && LW(car + 20) == driver) slot = s;
    }
    if (const u32 name = slot >= 0 ? g_prints.name(slot) : 0) c.r[2].d[0] = (u64)(s64)(s32)name;
    else orig(c);
}
static void ours_for(Ctx &c, int argument)
{
    if (!g_our_name || c.r[argument].w[0] != g_our_name) return;
    if (const u32 name = g_prints.name(g_lan.told.slot)) c.r[argument].d[0] = (u64)(s64)(s32)name;
}
void HOOK_SetString__16FlailerTextChunkPCc(Ctx &c, void (*orig)(Ctx &))
{
    ours_for(c, 5);
    orig(c);
}

// ---- the results' screen -----------------------------------------------------------------------------------------------------------------------------
namespace {
// Its rows' texts are found by name, the row's number in it. A name there has room for 8 letters: while the screen is up, a text object of ours with
// room for 31 stands in the place of each in the screen's list
struct ResultRows {
    u32 name[kLanSeats] = {}, place[kLanSeats] = {}, time[kLanSeats] = {};
    u32 theirs[kLanSeats] = {};                 // the object that ours has the place of
    bool filled = false;                        // the screen is being filled now

    void find()
    {
        if (name[0]) return;
        const auto hash = [](u32 format, int row) { return pc_call(0x1dc4d0, format, (u32)row + 1); };             // SprintfAndHash
        for (int i = 0; i < kLanSeats; i++) name[i] = hash(0x331460, i), place[i] = hash(0x331458, i), time[i] = hash(0x2b8e90, i);
    }
    static int row(const u32 (&of)[kLanSeats], u32 hash)
    {
        const u32 *at = std::find(of, of + kLanSeats, hash);
        return hash && at != of + kLanSeats ? (int)(at - of) : -1;
    }
    static void in_place_of(u32 out, u32 in)    // in the list: +0 the next, +4 the one before
    {
        const u32 next = LW(out), before = LW(out + 4);
        SW(in, next), SW(in + 4, before), SW(before, in), SW(next + 4, in);
    }
    void room(u32 screen, int i)
    {
        const u32 text = i >= 0 && !theirs[i] ? pc_call(0x143d50, screen, name[i], 1) : 0;  // FindFlailerObject
        if (!text || LW(text + 84) >= kNameRoom || LW(text - 4) < 100) return;              // (+84 its room; the block's size is before it)
        const u32 ours = g_prints.texts + (u32)i * kTextRoom;
        memset(host(ours), 0, kTextRoom);
        memcpy(host(ours), host(text), std::min(LW(text - 4), kTextRoom - 1));
        SW(ours + 84, kNameRoom);
        SW(ours + 44, 0), SB(ours + 43, 5);                                                 // drawn anew
        in_place_of(text, ours);
        theirs[i] = text;
    }
    void give_back()                            // before the screen is unloaded
    {
        for (int i = 0; i < kLanSeats; i++) if (theirs[i]) in_place_of(g_prints.texts + (u32)i * kTextRoom, theirs[i]), theirs[i] = 0;
    }
    // whose the row is, by the race's statistics: a count, and 100 bytes a row from +12, the car's number in +4
    static int slot(int i)
    {
        const u32 stats = 0x2fc3dc;
        return (u32)i < LW(stats) ? lan_slot_of_car(pc_call(0x14d508, LW(gp() - 22120), LW(stats + 16 + 100 * (u32)i))) : -1;    // World::GetCar
    }
} g_rows;
}   // namespace

void HOOK___17RaceResultsScreeni(Ctx &c, void (*orig)(Ctx &))
{
    if (lan_race() && lan_cars_found()) g_rows.find(), g_rows.filled = true;
    orig(c);
    g_rows.filled = false;
}
void lan_results_frame(const std::string &screen)
{
    static bool up;
    const bool now = screen == "Race Results";
    if (up && !now) g_rows.give_back();
    up = now;
}

// Who left has no place, and who has not finished no time: the game prints its guess. (screen, the text's name, the format, what to print)
void HOOK_FlailerPrintf__FiiPCce(Ctx &c, void (*orig)(Ctx &))
{
    const auto print = [&c](Word words) { c.r[6].d[0] = (u64)(s64)(s32)g_prints.word[AS_IT_IS], c.r[7].d[0] = (u64)(s64)(s32)g_prints.word[words]; };
    const u32 text = c.r[5].w[0];
    if (lan_between(LAN_FINISHED, LAN_ALONE))
        if (const int i = ResultRows::row(g_rows.time, text); i >= 0) {
            const int slot = ResultRows::slot(i);
            const u32 finish = slot >= 0 ? g_lan.racers[slot].finish : 1;
            if (finish == kKnockedOut) print(IS_OUT);
            else if (finish == kArrested) print(ARRESTED);
            else if (slot >= 0 && left_unfinished(slot)) print(LEFT_IT);
            else if (finish == kTimeRanOut) print(TIME_UP);
            else if (!finish && slot != g_lan.told.slot) print(RACING);
        }
    if (g_rows.filled) {
        g_rows.room(c.r[4].w[0], ResultRows::row(g_rows.name, text));
        if (const int i = ResultRows::row(g_rows.place, text); i >= 0)
            if (const int slot = ResultRows::slot(i); slot >= 0 && left_unfinished(slot)) print(NO_PLACE);
        ours_for(c, 7);
    }
    orig(c);
}
