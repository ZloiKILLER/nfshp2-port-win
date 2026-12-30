// The others' cars in a LAN race, and the traffic and the police everybody shares (recomp/docs/online.md). Each is driven by one player's game, which says
// 15 or 30 times a second where it is; here our own are said to the others, and theirs are shown in our world where their games have them at that time of the
// race. How a car moves between two words of it: car_motion.h; the game's side of a car: game_car.h.
#include "lan_cars.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "car_messages.h"
#include "game_car.h"
#include "lan_clock.h"
#include "lan_race.h"
#include "race_mods.h"

namespace {
using car::GameCar;
using car::Pose;
using car::Track;
using car::Vec3;
using car::Word;

const float kSilentMs = 2000;                   // no word of a player's car for so long: the computer drives it until there is one
const float kTouchMs = 250;                     // how a touch in our world wears off a car another game drives: that game says so itself by then
enum : u32 { INFO_TRAFFIC = 3 };                // DriverInfo::DriverType (+8): the racers' are below it, the police's above

struct {                                        // our world's step
    float ms = 33.3f;                           // how long it is
    double began = 0;                           // and since when it is made (lan_now_ms)
} g_step;
// what is left of something after this step, that wears off so fast (to a third in `ms`)
float wears_off(float ms) { return std::exp(-g_step.ms / ms); }

// ---- the cars -----------------------------------------------------------------------------------------------------------------------------------------
// A touch of a car we show with one of ours (HOOK_Resolve): with which body, since when, and how much of that one's speed it may take in all and has taken
struct Touch {
    u32 with = 0;
    float first = 0, last = 0, most = 0, taken[2] = {};
};
// A car of our world that another player's game drives
struct Shown {
    GameCar car;
    Track track;                                // what that game says of it
    float heard = 0;                            // our race's time when it said something last
    bool there = false;                         // it has been put where its game has it
    bool waits = false;                         // its game stands still: so does the car (MSG_HOLD), until there is a word again
    Vec3 pushed;                                // the speed a touch here gave it
    Touch touch;
    char how = '-';                             // for the log: a Track::How, b before the lights, s silent, w waits
    float wrong = 0;                            // and how far it was from where it should be, m
    Pose put;                                   // where this step began with it,
    bool stepped = false;                       // if it did

    bool hear(const Word &w);
    void show(double ahead);
    void put_it(const Pose &p) { put = p, stepped = true, car.put(p); }
    void stays();                               // after the step
};
struct Player {
    Shown shown;
    TheirTime time;
    bool left = false;                          // gone: the computer drives the car on
    bool out = false;                           // the car is not on the road any more (lan_cars_out): nobody moves it
    bool silent = false;                        // for kSilentMs, and the computer drives meanwhile
    bool asked = false;                         // who drives the car in our world has been said to the game,
    GameCar::Driver driver = GameCar::NOBODY;   // and who that is
    // what its own driver does
    float steers = 0, steer = 0;                // the front wheels, 1/65536 of a turn: as they are to stand, and as they do
    float brake = 0;
    u8 does = 0;                                // StateMessage's bits
    bool acts = false, honks = false;           // it is shown so; its horn is heard

    void drives(GameCar::Driver d) { if (!out && !(asked && driver == d)) asked = true, driver = d, shown.car.set_driver(d); }
    bool played() const { return shown.car && !left && !silent; }
    bool seen() const { return shown.there && played() && !out; }
    void step(int slot);
    void act();                                 // before the step
    void looks();                               // and after it
    void rest();                                // nobody says any more what its driver does
};
// A car of the traffic or of the police: the same in every game, and somebody's to drive
struct Shared : Shown {
    int owner = -1;                             // a slot. The traffic: -1 not known yet; the police: our own game's, or nobody's (lan_police.cpp)
    bool oncoming = false;                      // the traffic: it goes against the race
    void theirs(GameCar::Mover own);
};

struct {
    bool on = false, found = false, has_traffic = false;
    int me = 0;
    u32 slots = 0, bots = 0, seed = 0;          // who races and which of them are the computer's (a bit each), the host's number
    int keeper = -1;                            // whose game drives those (lan_cars_keeper)
    bool lit = false;                           // the lights have gone,
    u32 lit_at = 0;                             // when the world's timer had this
    RaceClock clock;
    Player players[kLanSeats];
    Shared traffic[kTraffic], police[kPoliceMost];
    u8 paint[kTraffic] = {};
    bool traffic_said = false;                  // with the last word of our own car

    bool races(int slot) const { return slots >> slot & 1; }
    bool bot(int slot) const { return bots >> slot & 1; }
    u32 people() const { return slots & ~bots; }
    bool bots_here() const { return keeper < 0 || keeper == me; }       // the computer's racers are our own game's to drive
} const kNoRace;
auto g_race = kNoRace;

u32 global(u32 below_gp) { return LW(g_pc_ctx->r[28].w[0] - below_gp); }
u32 world() { return global(22120); }
u32 world_ticks() { return global(19576); }     // 4000 a second. It moves on after the step (MainLoop), so all through the step it has the time of its beginning
float race_ms() { return g_race.lit ? (float)(s32)(world_ticks() - g_race.lit_at) / 4 : -1.0e9f; }

bool Shown::hear(const Word &w)
{
    if (!track.hear(w)) return false;
    heard = race_ms();
    return true;
}

// Before the step: the car goes where its game has it as the step begins, and the step then takes it on as it takes any. ahead: that game's race clock, of ours
void Shown::show(double ahead)
{
    Word w = track.last();
    if (waits && there) {
        how = 'w', w.stop();
        put_it(w);
        return;
    }
    if (g_race.lit && w.at >= 0) how = track.at(race_ms() + ahead, w);
    else how = 'b', w.speed = {};
    // It is not quite there: a word came late, or it goes otherwise than we thought. That is made up over a moment, the turn sooner than the place, so that
    // nothing jerks. Five metres and more are a crash or a reset over there, and made up at once
    if (const u32 body = there ? car.body() : 0) {
        const Pose is = GameCar::of_body(body);
        const Vec3 off = is.place - w.place;
        wrong = length(off);
        if (wrong < 5) w.place = w.place + off * wears_off(116), w.axes = between(w.axes, is.axes, wears_off(48));
    }
    pushed = pushed * wears_off(kTouchMs);
    w.speed = w.speed + pushed;
    put_it(w);
    there = true;
}
// After it. A car has been seen to be thrown out of the world by our own step, and to be for half a minute, though its body was put right before each: what lies
// beside the body, its wheels and its forces, is as the blow has left it. So it is put down anew, and all of that with it, before anybody sees it there
void Shown::stays()
{
    if (!stepped) return;
    stepped = false;
    const float off = length(car.pose().place - (put.place + put.speed * (g_step.ms / 1000)));
    if (off < 5) return;                        // (and what is no number is not below it)
    fprintf(stderr, "lan: at %.0f ms car %08x, another's, is thrown %.3g m away: it is put down anew\n", race_ms(), (u32)car, off);
    car.put_down(put), car.put(put);
    pushed = {};
}

void Player::act()
{
    acts = true;
    shown.car.brake(0);                         // (it goes as it is said to go, and brakes no more than that)
    shown.car.flash(does & StateMessage::LIGHTS);
    if (const bool horn = does & StateMessage::HORN; horn != honks) honks = horn, shown.car.honk(horn);
    if (g_race.lit) shown.car.burst_tyres(does & StateMessage::TYRES);
}
// The front wheels turn to where they are to be in a twentieth of a second: a word has them as they were a step ago, and the next one is a step away
void Player::looks()
{
    steer = steers + (steer - steers) * wears_off(50);
    shown.car.steer((int16_t)std::lround(steer));
    shown.car.brake(brake);
    shown.car.reverse(does & StateMessage::REVERSE);
}
void Player::rest()
{
    if (!acts) return;
    acts = false, steers = steer = brake = 0, does = 0;
    shown.car.flash(false);
    if (honks) honks = false, shown.car.honk(false);
}
void Player::step(int slot)
{
    time.step(g_race.clock, g_step.ms);
    if (!shown.car) return;
    const bool bot = g_race.bot(slot);
    if (left || (bot && g_race.bots_here())) return rest(), drives(GameCar::COMPUTER);
    shown.how = '-', shown.wrong = 0;
    const bool now_silent = g_race.lit && shown.heard > 0 && race_ms() - shown.heard > kSilentMs;
    if (now_silent != silent) {
        silent = now_silent;
        fprintf(stderr, silent ? "lan: slot %d is not heard any more: the computer drives its car\n" : "lan: slot %d is heard again\n", slot);
    }
    if (silent) {
        shown.how = 's';
        rest();
        if (shown.there) drives(GameCar::COMPUTER);
        return;
    }
    if (out) return rest();
    if (shown.track.empty()) return;
    if (shown.there) drives(GameCar::NOBODY);
    else fprintf(stderr, "lan: slot %d has its car on the road\n", slot);
    shown.show((bot ? g_race.players[g_race.keeper].time : time).ahead());
    drives(GameCar::NOBODY);                    // (at first the computer has it, and gives it throttle: a car that stands with its wheels spinning)
    act();
}

// Before the step, of a car that is not ours to drive. In our world it needs a body, or nothing could touch it: MELLOW is what the game gives a car of the traffic
// that somebody drives into. As our own game moves such a car it has none; `own` is what it has there
void Shared::theirs(GameCar::Mover own)
{
    const Player &from = g_race.players[owner];
    if (track.empty()) return;
    waits = from.shown.waits;
    if (!waits && race_ms() - heard > kSilentMs) return;
    if (!there) {
        if (car.mover() == GameCar::MELLOW) car.set_mover(own);
        car.put_down(track.last());
        pushed = {};
    }
    if (car.mover() != GameCar::MELLOW) car.set_mover(GameCar::MELLOW);
    show(from.time.ahead());
}

// The traffic: whose each car is now, and those of the others
void step_traffic()
{
    if (!g_race.has_traffic) return;
    u32 there = 1u << g_race.me;
    for (int s = 0; s < kLanSeats; s++) if (s != g_race.me && (g_race.people() >> s & 1) && g_race.players[s].played()) there |= 1u << s;
    for (int k = 0; k < kTraffic; k++) {
        Shared &c = g_race.traffic[k];
        if (!c.car) continue;
        const int was = c.owner, now = traffic_owner(k, g_race.seed, g_race.people(), there);
        const bool ours = now == g_race.me;
        if (now != was) {
            if (was >= 0) fprintf(stderr, "lan: traffic %d goes from slot %d to %d\n", k, was, now);
            if (ours && was >= 0) {                             // from where it is, and the way it went
                c.car.set_mover(GameCar::RAILS), c.car.set_driver(GameCar::TRAFFIC);
                if (const u32 driver = c.car.controller(); car::points_somewhere(driver)) SB(driver + 0x2d0, !c.oncoming);
            } else if (!ours && (was < 0 || was == g_race.me)) c.car.set_driver(GameCar::NOBODY);
            const GameCar same = c.car;
            c = Shared(), c.car = same, c.owner = now;
        }
        if (!ours && now >= 0 && g_race.lit) c.theirs(GameCar::RAILS);
    }
}
void step_police()
{
    if (g_race.lit) for (Shared &c : g_race.police) if (c.owner >= 0) c.theirs(GameCar::POLICE);
}

// ---- the words ----------------------------------------------------------------------------------------------------------------------------------------
TrafficCar28 packed(const Pose &p)
{
    float f[18];
    memcpy(f, &p, sizeof f);
    TrafficCar28 c = {};
    traffic_pack(c, f, f + 3, f + 6);
    return c;
}
Word unpacked(const TrafficCar28 &c, double at)
{
    float f[18] = {};
    traffic_unpack(c, f, f + 3, f + 6);
    Word w;
    memcpy(static_cast<Pose *>(&w), f, sizeof f), w.at = at;
    return w;
}

void say_a_car(int slot, GameCar c, const float *times)
{
    if (!c) return;
    const Pose now = c.pose();
    StateMessage said;
    said.seed = (u8)g_race.seed;
    memcpy(said.times, times, sizeof said.times), memcpy(said.body, &now, sizeof said.body);
    said.steer = c.steering(), said.brake = (u8)std::lround(std::clamp(c.brake(), 0.0f, 1.0f) * 255);
    said.does = (u8)(c.burst_tyres() | (c.honks() ? StateMessage::HORN : 0) | (c.in_reverse() ? StateMessage::REVERSE : 0) | (c.flashes() ? StateMessage::LIGHTS : 0));
    lan_say_of(slot, &said, sizeof said);
}
void say_our_bots(const float *times)
{
    if (g_race.keeper != g_race.me) return;
    for (int s = 0; s < kLanSeats; s++) if (g_race.bot(s) && !g_race.players[s].out) say_a_car(s, g_race.players[s].shown.car, times);
}
// the cars of the traffic that are ours to drive, four a message
void say_our_traffic(const float *times)
{
    std::vector<TrafficCar28> ours;
    for (int k = 0; k < kTraffic; k++) {
        const GameCar c = g_race.traffic[k].car;
        if (!c || g_race.traffic[k].owner != g_race.me) continue;
        const u32 driver = c.controller();                      // a TrafficDriver
        const bool oncoming = c.driver() == GameCar::TRAFFIC && car::points_somewhere(driver) && !LB(driver + 0x2d0);
        ours.push_back(packed(c.pose()));
        ours.back().k = (u8)k, ours.back().flags = (u8)(1 | c.lights() << 1 | oncoming << 3);
    }
    for (size_t first = 0; first < ours.size(); first += kTrafficMost) {
        const size_t count = std::min(ours.size() - first, kTrafficMost);
        u8 m[kTrafficHead + kTrafficMost * sizeof(TrafficCar28)] = {MSG_CARS, (u8)g_race.seed};
        memcpy(m + 2, times, kTimesEnd - 2), m[kTimesEnd] = (u8)count;
        memcpy(m + kTrafficHead, &ours[first], count * sizeof(TrafficCar28));
        lan_say(m, kTrafficHead + count * sizeof(TrafficCar28));
    }
}

// A word of a shared car. When it is farther on than it can have driven its game has put it down elsewhere, ahead of its player: it begins anew there
bool hear_shared(Shared &c, const TrafficCar28 &said, double at)
{
    const Word w = unpacked(said, at);
    if (!c.track.empty() && w.at > c.track.last().at) {
        const Vec3 gone = w.place - c.track.last().place;
        const double can = 20 + 60 * (w.at - c.track.last().at) / 1000;
        if (std::hypot(gone.x, gone.y) > can) c.track.forget(), c.there = false;
    }
    return c.hear(w);
}

// ---- which car is whose -------------------------------------------------------------------------------------------------------------------------------
// The traffic: by its place among the race's drivers (TheRaceParameters) it is the same one of the six in every game. Its colour is the seed's, which that list has
// (lan_race.cpp); as it was put on the road it got one at random (TrafficTeleporter::PlaceNewCar)
void name_traffic(GameCar c)
{
    const u32 parameters = 0x31a898, first = LW(parameters + 772), count = LW(parameters + 776), size = 24, info = c.info();
    if (info < first || (info - first) % size || (info - first) / size >= count) return;
    int k = 0;
    for (u32 other = first; other != info; other += size) k += LW(other + 8) == INFO_TRAFFIC;
    if (k >= kTraffic) return;
    g_race.traffic[k].car = c;
    c.paint(g_race.paint[k]);
    fprintf(stderr, "lan: traffic %d: car %08x, model %u, skin %u\n", k, (u32)c, c.model(), c.skin());
}

// ---- the log ------------------------------------------------------------------------------------------------------------------------------------------
const bool kLogs = getenv("HP2_NETDEBUG") != nullptr;
// HP2_NETTRACE: from when to when, ms of the race, each step is logged: "FROM-TO", "FROM" or "all"
struct Traced {
    float from = 30000, to = 33000;
    Traced()
    {
        const char *said = getenv("HP2_NETTRACE");
        if (!said) return;
        if (sscanf(said, "%f-%f", &from, &to) != 2) to = 1.0e9f;
        if (!strcmp(said, "all")) from = 0;
    }
};
void add(std::string &line, const char *format, ...)
{
    char some[200];
    va_list of;
    va_start(of, format);
    vsnprintf(some, sizeof some, format, of);
    va_end(of);
    line += some;
}
void add_shown(std::string &line, const Shown &c)
{
    const Pose p = c.car.pose();
    add(line, " %.3f %.3f %.3f %.1f m/s %c%u off %.3f", p.place.x, p.place.y, p.place.z, length(p.speed), c.how, (u32)c.car.mover(), c.wrong);
}
}   // namespace

// One line has it all: "lan: cars at T ms (this step's ms; this computer's clock, by which the logs of games on one computer lie side by side)", then ours, the
// others' and the shared ones, each after a bar: whose, where its body is, how fast, how it is shown with its MovementMode, how far off it was
void lan_cars_log()
{
    static float next;
    if (!kLogs || !g_race.lit) { next = 0; return; }
    static const Traced traced;
    const float now = race_ms();
    if (now < next && !(now >= traced.from && now < traced.to)) return;
    if (now >= next) next = std::floor(now / 1000) * 1000 + 1000;
    std::string line;
    add(line, "lan: cars at %.1f ms (%.1f; %.1f) | us, slot %d:", now, g_step.ms, lan_now_ms(), g_race.me);
    if (const GameCar ours = pc_player_car()) {
        const Pose p = ours.pose();
        add(line, " %.3f %.3f %.3f %.1f m/s", p.place.x, p.place.y, p.place.z, length(p.speed));
    }
    for (int s = 0; s < kLanSeats; s++) {
        const Player &p = g_race.players[s];
        if (!p.shown.car) continue;
        add(line, " | slot %d:", s), add_shown(line, p.shown), add(line, ", %d words, %+.0f ms%s%s", p.shown.track.size(), p.time.ahead(), p.left ? ", left" : "", p.out ? ", out" : "");
    }
    for (int k = 0; k < kTraffic; k++) if (g_race.traffic[k].car) add(line, " | traffic %d of %d:", k, g_race.traffic[k].owner), add_shown(line, g_race.traffic[k]);
    for (int k = 0; k < kPoliceMost; k++) if (g_race.police[k].owner >= 0) add(line, " | police %d of %d:", k, g_race.police[k].owner), add_shown(line, g_race.police[k]);
    fprintf(stderr, "%s\n", line.c_str());
}

// ---- the game's own functions -------------------------------------------------------------------------------------------------------------------------
// Contact::Resolve: two things (+12 and +16) have met. If one is a car of the traffic or of the police that another game drives, that game sees the touch a moment
// later, as it sees our car: what the car gets here goes on for that moment (Shown::pushed). And it is where its game has it however hard it is hit here, so to
// ours it would be as a wall: what ours takes is held to its share of the speed the two met at, and a little more while they stay in touch.
void HOOK_Resolve__7Contact(Ctx &c, void (*orig)(Ctx &))
{
    const u32 contact = c.r[4].w[0];
    Shown *shown = nullptr;
    u32 thing[2] = {};
    int its = 0;
    if (lan_race() && g_race.lit)
        for (int i = 0; i < 2; i++) {
            thing[i] = LW(contact + 12 + 4 * i);
            for (Shared &p : g_race.police) if (p.owner >= 0 && p.there && p.car.thing() == thing[i]) shown = &p, its = i;
            for (Shared &t : g_race.traffic) if (t.car && t.there && t.owner != g_race.me && t.car.thing() == thing[i]) shown = &t, its = i;
        }
    if (!shown) { orig(c); return; }
    u32 body[2] = {};                                           // (what stands fast has none)
    float was[2][2] = {}, mass[2] = {}, got[2][2] = {};
    const auto speed = [&](int i, int k) { return car::real(body[i] + car::BODY_MOMENTUM + 4 * (u32)k) / mass[i]; };
    for (int i = 0; i < 2; i++) {
        if (car::points_somewhere(thing[i]) && LB(thing[i] + 12) == 0 && car::points_somewhere(LW(thing[i] + 96))) body[i] = LW(thing[i] + 96), mass[i] = car::real(body[i] + car::BODY_MASS);
        if (!(mass[i] > 0.01f && mass[i] < 1000.0f)) body[i] = 0;
        for (int k = 0; k < 2 && body[i]; k++) was[i][k] = speed(i, k);
    }
    orig(c);
    const int other = 1 - its;
    const u32 ours = body[other];
    if (!body[its] || !ours) return;
    for (int i = 0; i < 2; i++) for (int k = 0; k < 2; k++) got[i][k] = speed(i, k) - was[i][k];
    const float its_blow = std::hypot(got[its][0], got[its][1]), met_at = std::hypot(was[0][0] - was[1][0], was[0][1] - was[1][1]);
    if (its_blow < 40) {
        shown->pushed = shown->pushed + Vec3{got[its][0], got[its][1], 0};
        const float all = std::hypot(shown->pushed.x, shown->pushed.y), most = 15;
        if (all > most) shown->pushed.x *= most / all, shown->pushed.y *= most / all;
    }
    const float now = race_ms();
    Touch &t = shown->touch;
    if (t.with != ours || now < t.last || now - t.last > 400) {
        if (kLogs) fprintf(stderr, "lan: at %.0f ms car %08x, another's, meets %08x at %.1f m/s, gets %.1f and gives %.1f\n", now, (u32)shown->car, ours, met_at, its_blow, std::hypot(got[other][0], got[other][1]));
        t = Touch(), t.with = ours, t.first = now;
        t.most = std::max(0.5f, met_at * 1.1f * mass[its] / (mass[0] + mass[1]));
    }
    t.last = now;
    const float sum[2] = {t.taken[0] + got[other][0], t.taken[1] + got[other][1]}, all = std::hypot(sum[0], sum[1]);
    const float most = t.most + (now - t.first) * 1.5f / 1000, keep = all > most ? most / all : 1;
    for (int k = 0; k < 2; k++) {
        t.taken[k] = sum[k] * keep;
        const float less = t.taken[k] - sum[k];
        if (less == 0) continue;
        const u32 momentum = ours + car::BODY_MOMENTUM + 4 * (u32)k, its_speed = ours + car::BODY_SPEED + 4 * (u32)k;
        car::set_real(momentum, car::real(momentum) + less * mass[other]);
        car::set_real(its_speed, car::real(its_speed) + less);
    }
}

// TrafficTeleporter in a race of several players: a car is put down elsewhere by the game that drives it only, not while another player has it near
// (the game asks that of its own player), nor beside another player, and it keeps its colour. 250 m is the game's own "in sight"
static bool near_another(u32 place)
{
    for (int s = 0; s < kLanSeats; s++) {
        const Player &p = g_race.players[s];
        if (!p.shown.car || p.left || p.out || g_race.bot(s)) continue;
        const Vec3 at = p.shown.car.place();
        if (std::hypot(at.x - car::real(place), at.y - car::real(place + 4)) < 250) return true;
    }
    return false;
}
static bool shared_traffic() { return g_race.has_traffic && g_race.found && lan_race(); }
// The function goes along the road by 50 m until a place is free, without an end of its own: after 1.5 km that only other players take up, a place
// near one of them is taken too, or eight players all round a short track would keep it looking for ever
static int g_places_refused;
void HOOK_TryToTeleportCar__17TrafficTeleporterP3Car(Ctx &c, void (*orig)(Ctx &))
{
    const u32 which = c.r[5].w[0];
    if (shared_traffic()) {
        for (const Shared &t : g_race.traffic) if (t.car == which && t.owner != g_race.me) return;
        if (near_another(which + GameCar::PLACE)) return;
    }
    g_places_refused = 0;
    orig(c);
}
void HOOK_CanPlaceCarHere__17TrafficTeleporterP21NearestRoutePointInfoP3Carb(Ctx &c, void (*orig)(Ctx &))
{
    const u32 point = LW(c.r[5].w[0] + 4);              // NearestRoutePointInfo's: its place first
    orig(c);
    if (!c.r[2].w[0] || !shared_traffic() || !car::points_somewhere(point) || g_places_refused >= 30) return;
    if (near_another(point)) g_places_refused++, c.r[2].d[0] = 0;
}
void HOOK_SwitchSkin__17TrafficTeleporterP3Car(Ctx &c, void (*orig)(Ctx &)) { if (!shared_traffic()) orig(c); }

// ---- the race's side: its beginning and its end --------------------------------------------------------------------------------------------------------
void lan_cars_begin(int slot, uint32_t slots, uint32_t bots, uint32_t seed, bool traffic)
{
    g_race = kNoRace;
    g_race.on = true, g_race.me = slot, g_race.slots = slots, g_race.bots = bots, g_race.seed = seed, g_race.has_traffic = traffic;
}
// The computer's racers go from one game to another: from where they are here, and what the last one said of them counts no more
void lan_cars_keeper(int slot)
{
    if (!g_race.on || !g_race.bots || slot == g_race.keeper) return;
    const bool here = g_race.bots_here();
    fprintf(stderr, "lan: the computer's racers go from slot %d to %d\n", g_race.keeper, slot);
    g_race.keeper = slot;
    for (int s = 0; s < kLanSeats; s++) {
        Player &p = g_race.players[s];
        if (!g_race.bot(s) || !p.shown.car) continue;
        const GameCar car = p.shown.car;
        const bool there = p.shown.there || (here && g_race.lit);
        p.rest();
        p.shown = Shown(), p.shown.car = car, p.silent = false;
        if (g_race.bots_here()) continue;
        p.shown.there = there;                                  // (a step of ours has it there already: what is missing to the first word is made up over a moment)
        if (g_race.lit) p.shown.heard = race_ms();              // (and that one is to come soon)
    }
}
void lan_cars_end() { g_race = kNoRace; }
void lan_cars_paint(int k, uint8_t skin) { if (k >= 0 && k < kTraffic) g_race.paint[k] = skin; }

// The world is there: whose each of its cars is, by the driver it was made for, one of the race's list, where lan_race.cpp has put every player in. The cars whose
// driver is nobody we know go to the players who have none, by their order. The police's cars are lan_police.cpp's to find
void lan_cars_find()
{
    if (!g_race.on || !world()) return;
    std::vector<GameCar> nobodys;
    const auto lacks_one = [](int slot) { return slot >= 0 && slot != g_race.me && g_race.races(slot) && !g_race.players[slot].shown.car; };
    const u32 cars = world() + 0x2c, count = std::min(LW(world() + 0x1c), 40u);
    for (u32 i = 0; i < count; i++) {
        const GameCar c = LW(cars + 4 * i);
        if (!c || c == pc_player_car()) continue;
        const u32 type = c.info() ? LW(c.info() + 8) : 0;
        if (type == INFO_TRAFFIC) name_traffic(c);
        if (type >= INFO_TRAFFIC) continue;
        const int slot = lan_slot_of_driver(c.info());
        if (lacks_one(slot)) g_race.players[slot].shown.car = c;
        else nobodys.push_back(c);
    }
    size_t given = 0;
    for (int s = 0; s < kLanSeats; s++) {
        if (lacks_one(s) && given < nobodys.size()) g_race.players[s].shown.car = nobodys[given++];
        if (s != g_race.me && g_race.races(s)) fprintf(stderr, "lan: slot %d is car %08x%s\n", s, (u32)g_race.players[s].shown.car, g_race.bot(s) ? ", the computer's" : "");
        if (g_race.bot(s)) g_race.players[s].asked = true, g_race.players[s].driver = GameCar::COMPUTER;       // (the game has made it so)
    }
    g_race.found = true;
}
bool lan_cars_found() { return g_race.found; }
uint32_t lan_car(int slot)
{
    if (!g_race.on || slot < 0 || slot >= kLanSeats) return 0;
    return slot == g_race.me ? pc_player_car() : (u32)g_race.players[slot].shown.car;
}
int lan_slot_of_car(uint32_t which)
{
    for (int s = 0; which && s < kLanSeats; s++) if (lan_car(s) == which) return s;
    return -1;
}
void lan_cars_go() { g_race.lit_at = world_ticks(), g_race.lit = true; }
bool lan_cars_gone() { return g_race.lit; }
float lan_race_ms() { return race_ms(); }

// ---- what the others say -----------------------------------------------------------------------------------------------------------------------------
double lan_cars_times(int from, const uint8_t *m, double arrived)
{
    float times[2];                             // of the places, and as it was said
    memcpy(times, m + 2, sizeof times);
    if (times[0] >= 0) g_race.players[from].time.clock.heard(times[1], arrived);
    return times[0];
}
void lan_cars_state(int slot, int from, const uint8_t *m, size_t n, double arrived)
{
    StateMessage said;
    if (!g_race.on || n < sizeof said || (slot != from && (from != g_race.keeper || !g_race.bot(slot)))) return;
    memcpy(&said, m, sizeof said);
    Word w;
    memcpy(static_cast<Pose *>(&w), said.body, sizeof said.body), w.at = lan_cars_times(from, m, arrived);
    Player &p = g_race.players[slot];
    if (!p.shown.hear(w)) return;
    p.shown.waits = false;
    p.steers = said.steer, p.brake = said.brake / 255.0f, p.does = said.does;
}
void lan_cars_wait(int from)
{
    if (!g_race.on) return;
    for (int s = 0; s < kLanSeats; s++) {
        if (s != from && !(g_race.bot(s) && from == g_race.keeper)) continue;
        Shown &p = g_race.players[s].shown;
        p.heard = race_ms();
        if (!p.track.empty()) p.waits = true;
    }
}
void lan_cars_traffic(int from, const uint8_t *m, size_t n, double arrived)
{
    if (!g_race.on || !g_race.has_traffic || !g_race.lit || from == g_race.me || !traffic_sound(m, n)) return;
    const double at = lan_cars_times(from, m, arrived);
    for (int i = 0; i < m[kTimesEnd]; i++) {
        TrafficCar28 said;
        memcpy(&said, m + kTrafficHead + i * sizeof said, sizeof said);
        Shared &c = g_race.traffic[said.k];
        if (!c.car || c.owner != from || !hear_shared(c, said, at)) continue;         // (whose it is goes by turns: another's word of it is of before)
        c.oncoming = said.flags & 8, c.car.set_lights(said.flags >> 1 & 3);
    }
}
bool lan_cars_plays(int slot) { return g_race.on && g_race.players[slot & 7].played(); }
void lan_cars_left(int slot) { if (g_race.on && slot != g_race.me) g_race.players[slot].left = true; }
void lan_cars_out(int slot)
{
    Player &p = g_race.players[slot];
    if (!g_race.on || slot == g_race.me || p.out) return;
    p.rest();
    if (p.silent || g_race.bot(slot)) p.drives(GameCar::NOBODY);                    // (the computer would take it on, unseen)
    p.out = true;
}

// ---- the police's cars (lan_police.cpp) ----------------------------------------------------------------------------------------------------------------
void lan_cars_cop(int k, uint32_t which, int owner)
{
    Shared &c = g_race.police[k];
    c = Shared(), c.car = which, c.owner = owner;
}
void lan_cars_cop_state(int k, const TrafficCar28 &said, double at) { if (g_race.police[k].owner >= 0) hear_shared(g_race.police[k], said, at); }
TrafficCar28 lan_cars_packed(uint32_t which) { return packed(GameCar(which).pose()); }

// ---- the world's step --------------------------------------------------------------------------------------------------------------------------------
void lan_cars_begins() { g_step.began = lan_now_ms(); }
void lan_cars_before(float seconds)
{
    g_step.ms = std::clamp(seconds * 1000, 0.0f, 100.0f);
    if (g_race.lit) g_race.clock.heard(race_ms(), g_step.began);
    for (int s = 0; s < kLanSeats; s++) g_race.players[s].step(s);
    step_traffic();
    lan_police_before();
    step_police();
}
// and after it: where on the road those are that it did not drive itself
void lan_cars_after()
{
    for (Player &p : g_race.players) if (p.seen()) p.shown.stays(), p.shown.car.find_on_the_road(), p.looks();
    for (Shared &c : g_race.traffic) if (c.car && c.there) c.stays(), c.car.find_on_the_road();
    for (Shared &c : g_race.police) if (c.owner >= 0 && c.there) c.stays(), c.car.find_on_the_road();
}
// The places are those of the step's end, and the others know our clock by the time it is as we say them
void lan_cars_say()
{
    float times[2] = {-1, -1};
    if (g_race.lit) times[0] = race_ms() + g_step.ms, times[1] = race_ms() + (float)(lan_now_ms() - g_step.began);
    say_a_car(g_race.me, pc_player_car(), times);
    say_our_bots(times);
    if (!g_race.lit) return;
    if (g_race.has_traffic && (g_race.traffic_said = !g_race.traffic_said)) say_our_traffic(times);       // every other time: it drives steadily
    lan_police_say(times);
}
void lan_car_drives(uint32_t which, bool computer) { if (which) GameCar(which).set_driver(computer ? GameCar::COMPUTER : GameCar::NOBODY); }
