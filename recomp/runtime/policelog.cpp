// What the police say, in speed.log (issue 90, 2026-12-24: "the pursuing cop described the grey Elise as a black Mercedes, and
// sometimes it goes entirely silent"). The colour and the model are the chased car's own (GetChasedCarColour, the skin's PaintType),
// and the police announce the opponents they chase on the same radio, so a report of a wrong car says nothing without whose car it
// was; and the radio is silent by design for 9 to 16 s and more, so a report of silence says nothing without the reason. Hence:
//
//   police: 132.4 s "begin pursuit ID specific", 2.8 s: black mercedes cl55; chased: opponent CL55AMG "Tectile Grey"; player: ELISE "Gunmetal"
//   police: 133.0 s cut short: 0.3 of 2.8 s, the stream ended early
//   police: 170.2 s silent for 34 s in a chase: helicopter requested (2), a phrase dropped by chance (1)
//   police: race over: 14 said, 1 cut short, 5 dropped (3 by chance, 2 too late), longest silence 34 s, the player's chases 96 s
//
// How a phrase goes (retail SLUS_203.62). tPursuit calls speech::mgr_t::raise...: it fills the next of four contexts and
// pushSpeechEvent queues the event, two at most. mgr_t::update hands it to a state machine, which gives EA's library one event of its
// own (SPCH_AddEvent: the number, then its arguments); the library may drop it by chance (each event has its frequency in percent).
// cSEDWedge::Update, while nothing plays, lets the library choose among those that wait (one that waited too long is thrown out),
// gets the parts of the sentence and plays them as one stream (PlaySentence).
//
// Everything here only reads the game's memory: no random number is drawn and nothing is written, so races, replays and demos are the
// same with it and without.
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "police_events.h"
#include "policelog.h"
#include "ps2.h"
#include "spu2.h"

extern FILE *g_hle_log;

namespace {

// the game's variables, off gp
const int kRaceCoordinator = -22216, kWorld = -22120, kCarTypes = -20616, kSkins = -20612, kSkinCount = -20608, kStep = -19560,
          kSpeechMgr = -15624;
const u32 kBeACop = 0x31ab0c;                                   // TheRaceParameters.BeACop
const u32 kQueue = 0x32b7a8, kQueueLast = 32, kQueueItems = 100, kItemSize = 96, kItemArgs = 16;     // the library's gVoxEvents
const u32 kMgrFull = 1192 + 24, kMgrNext = 1220, kMgrCurrent = 1224, kMgrSpeaking = 1452;            // speech::mgr_t
const u32 kSegments = 68, kSegmentCount = 108, kStatus = 120, kSegmentSize = 264;                    // cSEDWedge, bSegment
const u32 kCops = 16, kPlayerCop = 12, kPursuits = 44, kQuiet = 10340, kQuietMost = 10344, kSupervisor = 10348;     // tCopManager
const u32 kChasedCar = 16, kRoadBlock = 20, kLevel = 1484, kLevelTime = 1524, kBlockTime = 1532, kChopper = 1580;   // tPursuit
const u32 kRide = 16, kPlayer = 24, kPlace = 96, kTyres = 2124;                                                     // Car
enum { PLAYING = 2, ENDED = 32 };                               // cSEDWedge's status
enum { RACING = 3, PAUSED = 6, AI_DEMO = 8 };                   // RaceCoordinator's state

const double kRate = 24000;             // every phrase on the disc is ADPCM at 24 kHz, 28 samples in 16 bytes, after a header of 48
const double kCutBy = 0.3;              // s: less than this short of its length is not cut short
const double kSilence = 30;             // s: a silence worth a line
const double kStuckAfter = 10;          // s past its length

enum Reason {
    SUPERVISOR, BLOCK_LATELY, JUST_BEGUN, LEVEL_UP, TYRES, BLOCK_NEAR, HELICOPTER,      // the game holds its tongue (AboutToSaySomething)
    CHANCE, LATE, REPLACED, QUEUE_FULL, NO_ROOM, NO_EVENT, NO_RECORDING,                // a phrase was asked for and dropped
    REASONS, DROPS = CHANCE
};
const char *const kReason[REASONS] = {
    "the supervisor about to speak", "a roadblock not long ago", "the chase has only begun", "the chase about to go up a level",
    "the chased car's tyres blown", "a roadblock near", "helicopter requested",
    "by chance", "too late", "for a newer one", "with two waiting already", "with no room in the queue", "with no such event", "with no recording",
};

const char *const kColours[] = {"black", "blue", "red", "yellow", "white", "silver", "gold", "purple", "green", "brown", "orange",
                                "light blue", "light green", "any colour"};
const char *const kModels[] = {
    "corvette z06", "mclaren f1", "lamborghini murcielago", "mercedes clk", "porsche 911 turbo", "dodge viper", "lamborghini diablo",
    "ferrari f50", "porsche carrera gt", "ferrari 360 spider", "bmw z8", "mercedes cl55", "jaguar xkr", "bmw m5", "aston martin db7",
    "lotus elise", "opel speedster", "vauxhall vx220", "mustang cobra r", "ford falcon", "holden hsv gts", "ford falcon xr8",
    "aston martin vanquish", "mercedes sl500", "mercedes sl55", "mclaren f1 lm", "ferrari 550 barchetta", "holden", "patrol car",
    "ferrari 360 challenge"};
// the events that name a car, and which of their arguments (from 1) are its colour and its model
const struct { u16 id; u8 colour, model; } kNaming[] = {{12, 6, 8}, {16, 4, 0}, {17, 4, 5}, {65, 4, 5}, {92, 2, 3}, {188, 0, 3}, {199, 4, 3}};

struct Named {                          // the car a phrase is about
    std::string text;
    u32 paint = 0;
};

std::mutex g_lock;                      // the game's thread, and the window's at the end; never held while the game's code runs
Named g_asked, g_context[4], g_item[16], g_chosen_car;
u32 g_chosen[9];                        // the chosen event and its arguments
bool g_have_chosen, g_adding;
Reason g_add_failed;
u32 g_cops;                             // the tCopManager of this race, once it has thought

struct Phrase {
    bool on, stuck;
    double length, world;               // s of sound, s of the race since it began
} g_phrase;

struct Race {
    double time, chased, silence, busy, longest;
    int said, cut, dropped[REASONS], why[REASONS];
} g_race;

float real(u32 at)
{
    const u32 bits = LW(at);
    float v;
    memcpy(&v, &bits, 4);
    return v;
}

bool there(u32 p) { return p >= 0x100000 && p < 0x10000000 && !(p & 3); }

std::string words(u32 at, int most)
{
    std::string s;
    for (int i = 0; i < most; i++) {
        const u8 ch = LB(at + i);
        if (ch < 0x20 || ch > 0x7e) break;
        s += (char)ch;
    }
    return s;
}

template <size_t N> std::string bits(u32 value, const char *const (&names)[N])
{
    std::string s;
    for (size_t i = 0; i < N; i++)
        if (value >> i & 1) s += (s.empty() ? "" : "/") + std::string(names[i]);
    return s;
}

// CL55AMG "Tectile Grey", by the car's ride: its type, its skin (GetSkinInfo's own search)
Named car_named(u32 gp, u32 car, bool whose)
{
    Named n;
    if (!there(car) || !there(LW(car + kRide))) return n;
    const u32 ride = LW(car + kRide), types = LW(gp + kCarTypes), skins = LW(gp + kSkins);
    const s32 type = (s32)LW(ride), skin = (s8)LB(ride + 5), count = (s32)LW(gp + kSkinCount);
    if (!there(types) || type < 0 || type > 255) return n;
    if (whose) n.text = LW(car + kPlayer) ? "player " : "opponent ";
    n.text += words(types + (u32)type * 1376, 32);
    for (s32 i = 0; there(skins) && i < count && i < 4096; i++) {
        const u32 s = skins + (u32)i * 64;
        if ((s32)LW(s) != type || (s32)LW(s + 4) != skin) continue;
        n.text += " \"" + words(s + 8, 32) + "\"";
        n.paint = LW(s + 40);
        break;
    }
    return n;
}

u32 player_pursuit()                    // tCopManager::FindPlayerPursuit
{
    if (LW(kBeACop)) {
        const s32 at = (s32)LW(g_cops + kPlayerCop);
        const u32 cop = at >= 0 && at < 7 ? LW(g_cops + kCops + 4 * (u32)at) : 0;
        const u32 p = there(cop) ? LW(cop) : 0;
        return there(p) ? p : 0;
    }
    u32 p = LW(g_cops + kPursuits);
    for (int i = 0; i < 16 && p != g_cops + kPursuits && there(p); i++, p = LW(p))
        if (there(LW(p + kChasedCar)) && LW(LW(p + kChasedCar) + kPlayer)) return p;
    return 0;
}

std::string all_chased(u32 gp)
{
    std::string s;
    u32 p = g_cops ? LW(g_cops + kPursuits) : 0;
    for (int i = 0; i < 16 && p != g_cops + kPursuits && there(p); i++, p = LW(p)) {
        const std::string one = car_named(gp, LW(p + kChasedCar), true).text;
        if (!one.empty()) s += (s.empty() ? "" : ", ") + one;
    }
    return s;
}

// what keeps the police from filling a silence now: the tests of TimeBasedSpeech and tPursuit::AboutToSaySomething, in their order
Reason held_by(u32 pursuit)
{
    const u32 car = LW(pursuit + kChasedCar), level = LW(pursuit + kLevel), block = LW(pursuit + kRoadBlock);
    if (real(g_cops + kSupervisor) > 0) return SUPERVISOR;
    if (real(pursuit + kBlockTime) > 8) return BLOCK_LATELY;
    if (level == 0) return JUST_BEGUN;
    if (level == 2 && real(pursuit + kLevelTime) < 13) return LEVEL_UP;
    if (LB(car + kTyres)) return TYRES;
    if (there(block)) {
        const float x = real(block + 68) - real(car + kPlace), y = real(block + 72) - real(car + kPlace + 4);
        if (x * x + y * y < 150.f * 150.f) return BLOCK_NEAR;
    }
    return LW(pursuit + kChopper) == 1 ? HELICOPTER : REASONS;
}

void dropped(Reason why)
{
    if (!g_cops) return;                // the menus' own speech
    g_race.dropped[why]++;
    g_race.why[why]++;
}

void silence_over()
{
    Race &r = g_race;
    if (r.silence > r.longest) r.longest = r.silence;
    if (r.silence >= kSilence) {
        std::string s;
        char one[96];
        for (int i = 0; i < REASONS; i++) {
            if (!r.why[i]) continue;
            snprintf(one, sizeof one, "%s%s%s (%d)", s.empty() ? "" : ", ", i >= DROPS ? "a phrase dropped " : "", kReason[i], r.why[i]);
            s += one;
        }
        if (r.busy >= 5) {              // the state machine waits for something that does not come
            snprintf(one, sizeof one, "%sthe speech manager busy for %.0f s", s.empty() ? "" : ", ", r.busy);
            s += one;
        }
        fprintf(g_hle_log, "police: %.1f s silent for %.0f s in a chase: %s\n", r.time, r.silence, s.empty() ? "no reason seen" : s.c_str());
    }
    r.silence = r.busy = 0;
    memset(r.why, 0, sizeof r.why);
}

// a phrase begins, `length` seconds of it
void phrase_begins(u32 gp, double length)
{
    silence_over();
    g_race.said++;
    g_phrase = {true, false, length, 0};
    const u32 id = g_have_chosen ? g_chosen[0] & 0xffff : 0xffff;
    const char *name = "unknown event";
    for (const auto &e : kSpeechEvents)
        if (e.id == id) name = e.name;
    std::string about;
    for (const auto &n : kNaming) {
        if (n.id != id || !g_have_chosen) continue;
        const u32 colour = n.colour ? g_chosen[n.colour] : 0, model = n.model ? g_chosen[n.model] : 0;
        const std::string c = bits(colour, kColours), m = bits(model, kModels);
        about = ": " + c + (c.empty() || m.empty() ? "" : " ") + m;
        if (n.id == 16) about += g_chosen[3] == 2 ? " exotic" : " sports car";
        if (colour && g_chosen_car.paint && colour != g_chosen_car.paint) about += " (the skin's own colour is " + bits(g_chosen_car.paint, kColours) + ")";
    }
    const bool one = !about.empty() && !g_chosen_car.text.empty();
    const std::string chased = one ? g_chosen_car.text : all_chased(gp);
    std::string player;
    if (!about.empty() && there(LW(gp + kWorld))) player = car_named(gp, LW(LW(gp + kWorld) + 44), false).text;
    fprintf(g_hle_log, "police: %.1f s \"%s\", %.1f s%s%s%s%s%s\n", g_race.time, name, length, about.c_str(), chased.empty() ? "" : "; chased: ",
            chased.c_str(), player.empty() ? "" : "; player: ", player.c_str());
}

// the phrase is over: how much of it the sound processor played (spu2.h), against how long it is
void phrase_ends(u32 gp, const char *how, bool by_game)
{
    if (!g_phrase.on) return;
    g_phrase.on = false;
    double played;
    if (!spu2_speech_played(played)) return;                    // no sound output: nothing to judge by
    played /= kRate;
    if (g_phrase.stuck || g_phrase.length - played < kCutBy) return;
    const u32 rc = LW(gp + kRaceCoordinator), state = there(rc) ? LW(rc) : 0;
    if (by_game && state != RACING && state != PAUSED && state != AI_DEMO) return;      // the race is over: what is being said goes with it
    g_race.cut++;
    fprintf(g_hle_log, "police: %.1f s cut short: %.1f of %.1f s, %s\n", g_race.time, played, g_phrase.length, how);
}

void race_over()
{
    Race &r = g_race;
    silence_over();
    int drops = 0;
    std::string s;
    char one[96];
    for (int i = DROPS; i < REASONS; i++) {
        if (!r.dropped[i]) continue;
        drops += r.dropped[i];
        snprintf(one, sizeof one, "%s%d %s", s.empty() ? "" : ", ", r.dropped[i], kReason[i]);
        s += one;
    }
    if (r.said || drops || r.chased > 0)
        fprintf(g_hle_log, "police: race over: %d said, %d cut short, %d dropped%s%s%s, longest silence %.0f s, the player's chases %.0f s\n", r.said, r.cut,
                drops, s.empty() ? "" : " (", s.c_str(), s.empty() ? "" : ")", r.longest, r.chased);
    g_race = {};
    g_phrase = {};
    g_cops = 0;
    g_have_chosen = false;
    g_asked = {};
    for (Named &n : g_context) n = {};
    for (Named &n : g_item) n = {};
}

}   // namespace

void police_log_race_over()
{
    std::lock_guard<std::mutex> hold(g_lock);
    race_over();
}

void police_log_library(u32 message)
{
    if (!g_adding) return;
    const std::string s = words(message, 64);
    if (s.find("not found") != std::string::npos) g_add_failed = NO_EVENT;
    else if (s.find("No slots") != std::string::npos) g_add_failed = NO_ROOM;
}

// tPursuit::GetChasedCarColour(this): asked just before each phrase that names a car
void HOOK_GetChasedCarColour__8tPursuit(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], pursuit = c.r[4].w[0];
    orig(c);
    std::lock_guard<std::mutex> hold(g_lock);
    g_asked = car_named(gp, LW(pursuit + kChasedCar), true);
}

// speech::mgr_t::pushSpeechEvent(this, event): into the queue with the context just filled, or nowhere when two wait already
void HOOK_pushSpeechEvent__Q26speech5mgr_ti(Ctx &c, void (*orig)(Ctx &))
{
    const u32 mgr = c.r[4].w[0], next = LW(mgr + kMgrNext);
    const bool full = LW(mgr + kMgrFull) != 0;
    const u32 rc = LW(c.r[28].w[0] + kRaceCoordinator), state = there(rc) ? LW(rc) : 0;
    orig(c);
    std::lock_guard<std::mutex> hold(g_lock);
    if (LW(mgr + kMgrNext) != next) {
        if (next < 4) g_context[next] = g_asked;
    } else if (full && (state == RACING || state == AI_DEMO)) dropped(QUEUE_FULL);      // a replay asks too, and is not to be heard
    g_asked = {};
}

// SPCH_AddEvent(u32 *event): its number (a u16) and its arguments; 0 when the library did not take it
void HOOK_SPCH_AddEvent(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0];
    g_adding = true;
    g_add_failed = CHANCE;
    orig(c);
    g_adding = false;
    std::lock_guard<std::mutex> hold(g_lock);
    if (!c.r[2].w[0]) {
        dropped(g_add_failed);
        return;
    }
    const u32 item = LW(kQueue + kQueueLast), mgr = LW(gp + kSpeechMgr), context = there(mgr) ? LW(mgr + kMgrCurrent) : 4;
    if (item < 16) g_item[item] = context < 4 ? g_context[context] : Named{};
}

// SPCHLOG_SaveEventRejected(event, when it came, why): 0 it waited too long, 3 a newer one was chosen; 1 and 4, it goes on waiting
void HOOK_SPCHLOG_SaveEventRejected(Ctx &c, void (*orig)(Ctx &))
{
    const u32 why = c.r[6].w[0];
    orig(c);
    std::lock_guard<std::mutex> hold(g_lock);
    if (why == 0) dropped(LATE);
    else if (why == 3) dropped(REPLACED);
}

// iSPCH_ChooseEvent(channel): the place in the queue of the event to speak, or -1
void HOOK_iSPCH_ChooseEvent(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    const u32 item = c.r[2].w[0];
    if (item >= 16) return;
    std::lock_guard<std::mutex> hold(g_lock);
    for (u32 i = 0; i < 9; i++) g_chosen[i] = LW(kQueue + kQueueItems + item * kItemSize + kItemArgs + 4 * i);
    g_chosen_car = g_item[item];
    g_have_chosen = true;
}

// cSEDWedge::PlaySentence(this, channel, volume): the parts the library gave, played as one stream
void HOOK_PlaySentence__9cSEDWedgeif(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0], parts = LW(self + kSegmentCount);
    double samples = 0;
    for (u32 i = 0; i < parts && i < 10; i++) {
        const u32 part = LW(self + kSegments + 4 * i), size = there(part) ? LW(part + kSegmentSize) : 0;
        if (size > 48) samples += (size - 48) / 16 * 28.;
    }
    spu2_speech_begins();
    orig(c);
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_cops) {
        if (parts && LW(self + kStatus) == PLAYING) phrase_begins(gp, samples / kRate);
        else if (!parts && g_have_chosen) dropped(NO_RECORDING);
    }
    g_have_chosen = false;
}

// cSEDWedge::Update(this), every frame: a phrase that has ended is seen here before the game begins the next one
void HOOK_Update__9cSEDWedge(Ctx &c, void (*orig)(Ctx &))
{
    if (g_phrase.on) {
        const u32 status = LW(c.r[4].w[0] + kStatus);
        std::lock_guard<std::mutex> hold(g_lock);
        if (status == ENDED) phrase_ends(c.r[28].w[0], "the stream ended early", false);
        else if (status != PLAYING) phrase_ends(c.r[28].w[0], "stopped by the game", true);
    }
    orig(c);
}

// tCopManager::TimeBasedSpeech(this), every step of the world: after 9 to 12 s without a word (4 more in Be The Cop) it asks for a
// phrase to fill the silence, or, when something forbids it now, begins to wait anew
void HOOK_TimeBasedSpeech__11tCopManager(Ctx &c, void (*orig)(Ctx &))
{
    const u32 gp = c.r[28].w[0], cops = c.r[4].w[0], rc = LW(gp + kRaceCoordinator);
    const float step = real(gp + kStep);
    const bool due = real(cops + kQuiet) + step > real(cops + kQuietMost);
    orig(c);
    const u32 state = there(rc) ? LW(rc) : 0;
    if (state != RACING && state != AI_DEMO) return;
    std::lock_guard<std::mutex> hold(g_lock);
    Race &r = g_race;
    g_cops = cops;
    r.time += step;
    if (g_phrase.on && !g_phrase.stuck && (g_phrase.world += step) > g_phrase.length + kStuckAfter) {
        double played = 0;
        if (spu2_speech_played(played)) {
            g_phrase.stuck = true;
            r.cut++;
            fprintf(g_hle_log, "police: %.1f s stuck: %.1f of %.1f s played, and %.0f s later the game still waits for its end\n", r.time, played / kRate,
                    g_phrase.length, g_phrase.world);
        }
    }
    const u32 pursuit = player_pursuit();
    if (!pursuit || !there(LW(pursuit + kChasedCar)) || LW(pursuit + kLevel) >= 4) {        // nobody after the player, or he is caught or has got away
        silence_over();
        return;
    }
    r.chased += step;
    if (g_phrase.on && !g_phrase.stuck) return;
    r.silence += step;
    const u32 mgr = LW(gp + kSpeechMgr);
    if (there(mgr) && LW(mgr + kMgrSpeaking)) r.busy += step;
    else if (due) {
        const Reason why = held_by(pursuit);
        if (why != REASONS) r.why[why]++;
    }
}
