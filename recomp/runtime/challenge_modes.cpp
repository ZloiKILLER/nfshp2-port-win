// Options > Extras > More Challenge Modes: the career's Time Trial, Delivery and Tournament in Challenge, for one's own car, track and
// Skill Level (the user, 2026-12-26: "make a test build with these modes").
//
// The game has the three only as events of its two trees, but everything a race of them needs is its own code and asks for the race's
// parameters, not for the career: the clock that counts down (Player's HUD), the end of a Time Trial at the first lap under the target
// (Race), the objective before the start and in the pause menu, the points 10-6-4-3-2-1-0-0 and the starting places by them (RaceEvent),
// the verdict in words. So a mode here is one of Challenge's own four with other parameters:
//
//      Time Trial      Free Run + RaceType 2, a target time, three laps at most
//      Delivery        Free Run + a target time, one lap of a point-to-point track
//      Tournament      Knockout + RaceType 5: Knockout's series of races is made by the game as an event of type 3 (SetupFakeRaceEvent...),
//                      here the event is made type 4, and all that follows, the next race, Restart Event, the end, is the career's
//
// Which mode a race is of is read from those parameters (race_mode), so a restart, the next race and the way back need nothing kept here.
// In the menus the save has Free Run or Knockout, which it knows, and the port's hp2.ini has which mode is meant (chosen).
//
// What the port gives itself, since the game has none outside its events: the target times (target_seconds) and the number of races (the
// row Races of the race's setup). The verdict's screen, the points' table and the results are the game's; they ask for the career's game
// types and are let in here. No car and no track is won in these modes: Free Run and Knockout give none for them.
//
// The same switch gives Single Race any number of opponents, where the game has one or the full grid (release repo issue 127; the user,
// 2026-12-27: "tie it to More Challenge Modes").
#include "challenge_modes.h"
#include "lan.h"
#include "pcconfig.h"
#include "pcmenu.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

enum Mode { NONE, TIME_TRIAL, DELIVERY, TOURNAMENT };       // hp2.ini's challenge_mode

// FrontendDatabase Fred
const u32 kFred = 0x2fc050;
const u32 kSkillLevel = kFred + 20;                         // ChallengeScreenData.mSkillLevel: 0 Beginner, 1, 2 Expert
const u32 kMenuBeACop = kFred + 28;                         // MainMenuOpts.BeACop
const u32 kMenuPolice = kFred + 32;                         // MainMenuOpts.mPolice: Hot Pursuit, not World Racing
const u32 kGrid = kFred + 36, kGridCops = kFred + 40;       // SingleRaceSetupData.mOpponentGrid and mOpponentGridCops (one player's Hot Pursuit)
const u32 kTrackSelection = kFred + 116;                    // RaceKnockoutSetupData.mKnockoutTracks: 0 Random, 1 Same
const u32 kGameType = kFred + 0x1072c, kNumPlayers = kFred + 0x10734, kPlayer1 = kFred + 0x10738;
const u32 FREE_RUN = 6, KNOCKOUT = 4, SINGLE_RACE = 3;
// RaceParameters TheRaceParameters
const u32 kRace = 0x31a898;
const u32 kTrack = kRace, kReverse = kRace + 12, kRaceType = kRace + 32, kTargetTime = kRace + 36, kPoint2Point = kRace + 40, kLaps = kRace + 44;
const u32 kNumOpponents = kRace + 52;                       // NumAICars
const u32 kStartPosition = kRace + 60, kHasObjective = kRace + 80, kObjectiveText = kRace + 84, kBeACop = kRace + 628;
const u32 RACE_TIME_TRIAL = 2, RACE_TOURNAMENT = 5;
// RaceEvent TheRaceEvent
const u32 kEvent = 0x31b600;
const u32 kState = kEvent + 4, kOldState = kEvent + 8, kNumber = kEvent + 104, kType = kEvent + 106, kNumTracks = kEvent + 112;
const u32 kNumRewards = kEvent + 114, kGoal = kEvent + 124, kTracks = kEvent + 212, kResult1Time = kEvent + 336 + 4;
const u16 EVENT_TIME_TRIAL = 1, EVENT_TOURNAMENT = 4, EVENT_DELIVERY = 5;
const u32 PASSED_OR_FAILED = 3;                             // GetStatus: 1 not tried, 2 in progress, 3 failed, 4 passed
// the game's functions
const u32 GetTrackInfo = 0x153420, IsTrackUnlocked = 0x24b760, GetSelectedRideInfo = 0x187af8, GetTranslatedString = 0x21e560, bSPrintf = 0x251398;
const u32 FlailerSetLanguageID = 0x1449a8, FlailerPrintf = 0x143e70, NewText = 0x2494e8, GetStatus = 0x202658, RacerRank = 0x200710;
const u32 RefreshNumOpponents = 0x1b7860;                   // RaceSetupBaseClass's, of Knockout's row Opponents
const u32 kHighestTrack = 0x330338, kCarTypes = 0x3358f0 - 20616;       // (the second: the pointer to the first CarTypeInfo)
// the game's texts, in all its languages
const int TEXT_TOURNAMENT = 59004, TEXT_TIME_TRIAL = 59005, TEXT_LAP_TARGET = 65000, TEXT_DELIVERY_TARGET = 65001, TEXT_OR_BETTER = 64001, TEXT_3RD = 61003;
const int TEXT_TRACK_SELECTION = 30007;
// the Challenge screen (ChallengeScreen) and its Race Type
const u32 kModeValue = 0x15dd325e, kModeRow = 0x52e039f4;
const u32 kEventTitle = 0x4703a605;                         // the verdict's heading, "EVENT %d PASSED"

const int kLapsAllowed = 3;                                 // a Time Trial's, as the career's
const int kGoalRank = 3;                                    // a Tournament is passed from this place up (Knockout's own event says the same)
const int kFewestRaces = 3, kMostRaces = 8;                 // (8: the event's own room for tracks)

bool time_set(u32 packed) { return packed && packed != 0x7fffffff; }

// the mode the menus are set to, on top of the game type they show
Mode chosen(u32 game)
{
    if (!g_cfg.more_challenge_modes) return NONE;
    const Mode mode = (Mode)g_cfg.challenge_mode;
    if (mode == TOURNAMENT) return game == KNOCKOUT ? mode : NONE;
    return game == FREE_RUN ? mode : NONE;
}

// the mode of the race that is on or has just been
Mode race_mode()
{
    if (LW(kBeACop)) return NONE;
    const u32 game = LW(kGameType), type = LW(kRaceType);
    if (game == KNOCKOUT) return type == RACE_TOURNAMENT ? TOURNAMENT : NONE;
    if (game != FREE_RUN || !time_set(LW(kTargetTime))) return NONE;
    return type == RACE_TIME_TRIAL ? TIME_TRIAL : LW(kPoint2Point) ? DELIVERY : NONE;
}

int mode_name(Mode mode) { return mode == TIME_TRIAL ? TEXT_TIME_TRIAL : mode == DELIVERY ? PC_TEXT_DELIVERY : TEXT_TOURNAMENT; }

int races() { return g_cfg.tournament_races < kFewestRaces ? kFewestRaces : g_cfg.tournament_races > kMostRaces ? kMostRaces : g_cfg.tournament_races; }

void answer(Ctx &c, bool yes) { c.r[2].d[0] = yes; }

// The target time. The career has one for ten of the fifteen routes, one car class each; a time for another class is that by how fast the
// classes are there on the whole (km/h over all ten), and a route without one is its length at the class's speed.
int target_seconds(int track, bool reverse, int car_class, int skill)
{
    static const struct { int track; bool reverse; int car_class, seconds; } career[] = {
        {13, false, 4, 300}, {22, false, 3, 190}, {22, true, 1, 195}, {32, false, 4, 185}, {33, false, 4, 375},
        {41, true, 1, 210},  {43, false, 2, 370}, {61, true, 4, 210}, {62, false, 2, 255}, {63, false, 4, 420},
    };
    static const float speed[5] = {185, 178, 170, 165, 155};           // by CarTypeInfo::CarClass, 0 the fastest
    const u32 info = pc_call(GetTrackInfo, (u32)track);
    if (!info) return 0;
    const int route = (s8)LB(info + 66);                                // (a route's other times of day are tracks of their own: SameAsTrackNumber)
    if (car_class < 0 || car_class > 4) car_class = 2;
    float seconds = 0;
    for (const auto &e : career) {
        if (e.track != route || (seconds && e.reverse != reverse)) continue;        // (the other direction's while there is none for this one)
        seconds = e.seconds * speed[e.car_class] / speed[car_class];
    }
    if (!seconds) {
        float miles;
        const u32 bits = LW(info + 80);
        memcpy(&miles, &bits, 4);
        seconds = miles * 1609.344f / (speed[car_class] / 3.6f);
    }
    if (skill == 0) seconds *= 1.10f;
    if (skill == 2) seconds *= 0.92f;
    const int whole = (int)std::lround(seconds / 5.0f) * 5;
    return whole < 30 ? 30 : whole;
}

int player_car_class()
{
    const u32 ride = pc_call(GetSelectedRideInfo, kPlayer1, LW(kGameType));
    const int type = ride ? (s32)LW(ride) : 0;
    return (s8)LB(LW(kCarTypes) + (u32)(type < 0 || type >= (int)pc_car_types() ? 0 : type) * 1376 + 230);
}

void objective(int text, u32 first, u32 second)
{
    pc_call(bSPrintf, kObjectiveText, pc_call(GetTranslatedString, (u32)text), first, second);
    SW(kHasObjective, 1);
}

// What the verdict's screen goes by after a Time Trial or a Delivery: the event as the career would have it, its state the player's time.
// Free Run has no event and nothing else reads this one; the career and Knockout set all of it anew. False with no time to judge: the
// player was arrested before a lap or the finish, and the career says nothing then either.
bool judge_time(Mode mode)
{
    const u32 time = LW(kResult1Time);                      // RaceEvent::RecordResults: the best lap of a Time Trial, else the race's
    if (!time_set(time)) return false;
    SH(kType, mode == TIME_TRIAL ? EVENT_TIME_TRIAL : EVENT_DELIVERY);
    SH(kNumber, 0);
    SH(kNumRewards, 0);
    SH(kGoal, 2);                                           // a time
    SH(kGoal + 2, 0);
    SW(kGoal + 4, LW(kTargetTime));
    SW(kState, kOldState);
    SW(kOldState, time);
    return true;
}

// Single Race's row Opponents. The save has none, one or the full grid there and nothing else: another number would be a wrong word and a
// race of nobody else on the PS2 and in the port's versions before this. So a number between the two is the full grid in the save, and
// hp2.ini has which number is meant, one for World Racing and one for Hot Pursuit, as the save has.
const u32 GRID_NONE = 0, GRID_ONE = 1, GRID_FULL = 2;

struct Grid {
    int fewest, full;                                       // the row's ends
    int *between;                                           // hp2.ini's number, 0 for none
};

// The full grids are the game's (SetupRaceParametersAfterRaceSetup): 8 cars, 4 with the police, 4 with two players
Grid grid()
{
    const bool police = LW(kMenuPolice) != 0;
    if (LW(kNumPlayers) == 2) return {0, 2, &g_cfg.opponents_race};         // (with the police two players have no such row)
    return {1, police ? 3 : 7, police ? &g_cfg.opponents_pursuit : &g_cfg.opponents_race};
}

// how many opponents a value of the save's is
int opponents(u32 saved)
{
    const Grid g = grid();
    if (saved != GRID_FULL) return (int)saved;
    return *g.between > g.fewest && *g.between < g.full ? *g.between : g.full;
}

u32 g_races_value;                                          // the row Races' value, where the game's setup screen reads and writes it

}   // namespace

// ---- the Challenge screen ---------------------------------------------------------------------------------------------------------

// Race Type, left or right: the game's four, then the three. (this, the game's own next index.) The caller writes the texts anew when
// this says that something changed.
void HOOK_MaybeChangeRaceType__15ChallengeScreeni(Ctx &c, void (*orig)(Ctx &))
{
    static const struct { u32 game; int index; Mode mode; } order[] = {
        {3, 0, NONE}, {KNOCKOUT, 1, NONE}, {5, 2, NONE}, {FREE_RUN, 3, NONE}, {FREE_RUN, 3, TIME_TRIAL}, {FREE_RUN, 3, DELIVERY}, {KNOCKOUT, 1, TOURNAMENT},
    };
    const int count = (int)(sizeof order / sizeof *order);
    const u32 self = c.r[4].w[0], players = self, game = self + 4, index = self + 24;
    const int step = (int)(c.r[5].w[0] - LW(index));
    if (!g_cfg.more_challenge_modes || LW(kMenuBeACop) || !step) {
        orig(c);
        return;
    }
    int at = 0;
    while (at < count - 1 && !(order[at].game == LW(game) && order[at].mode == chosen(LW(game)))) at++;
    do at = (at + (step > 0 ? 1 : count - 1)) % count;
    while (LW(players) == 2 && (order[at].mode == TIME_TRIAL || order[at].mode == DELIVERY));       // against the clock one drives alone
    SW(game, order[at].game);
    SW(index, (u32)order[at].index);
    g_cfg.challenge_mode = order[at].mode;
    pc_config_save();
    answer(c, true);
}

// The values' texts. Skill Level has no use in a Free Run of World Racing and is greyed there; the target time goes by it, so for the two
// modes of that kind the screen is written as for a Single Race.
void HOOK_ResyncChangeables__15ChallengeScreen(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], game = LW(self + 4), screen = LW(self + 20);
    Mode mode = LW(kMenuBeACop) ? NONE : chosen(game);
    if (LW(self) == 2 && (mode == TIME_TRIAL || mode == DELIVERY)) {
        g_cfg.challenge_mode = mode = NONE;                 // the second player has come in: Free Run, what it stands on
        pc_config_save();
    }
    if (mode == NONE) {
        orig(c);
        return;
    }
    if (mode != TOURNAMENT) SW(self + 4, 3);
    orig(c);
    SW(self + 4, game);
    g_pc_ctx = &c;
    pc_call(FlailerSetLanguageID, screen, kModeValue, (u32)mode_name(mode));
}

// the help line under the menu
void HOOK_ResyncBlurb__15ChallengeScreeni(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0];
    const Mode mode = c.r[5].w[0] == kModeRow && !LW(kMenuBeACop) ? chosen(LW(self + 4)) : NONE;
    if (mode == NONE) {
        orig(c);
        return;
    }
    g_pc_ctx = &c;
    pc_call(NewText, self + 180, (u32)(mode == TIME_TRIAL ? PC_TEXT_TIME_TRIAL_HELP : mode == DELIVERY ? PC_TEXT_DELIVERY_HELP : PC_TEXT_TOURNAMENT_HELP));
}

// ---- the race's setup: a Tournament's is Knockout's with the row Races before Track Selection -------------------------------------

// RaceSetupBaseClass::Attach(label, help, change, refresh, value): the screens are made of these. Races is a second row of the kind of Track
// Selection, whose two functions tell it by where its value is.
void HOOK_Attach__18RaceSetupBaseClassiiPM18RaceSetupBaseClassFP18RaceSetupBaseClassiPi_bPM18RaceSetupBaseClassFP18RaceSetupBaseClassii_vPi(Ctx &c, void (*orig)(Ctx &))
{
    if (c.r[5].w[0] == (u32)TEXT_TRACK_SELECTION && chosen(LW(kGameType)) == TOURNAMENT) {
        g_pc_ctx = &c;
        if (!g_races_value) g_races_value = pc_keep(4);
        SW(g_races_value, (u32)races());
        const Ctx saved = c;
        c.r[5].d[0] = sx32((u32)PC_TEXT_RACES);
        c.r[6].d[0] = sx32((u32)PC_TEXT_RACES_HELP);
        c.r[9].d[0] = sx32(g_races_value);
        orig(c);
        c = saved;
    }
    orig(c);
}

void HOOK_MaybeChangeTrackSetting__18RaceSetupBaseClassiPi(Ctx &c, void (*orig)(Ctx &))
{
    const u32 value = c.r[6].w[0];
    if (!g_races_value || value != g_races_value) {
        orig(c);
        return;
    }
    const int n = races() + (int)c.r[5].w[0];
    g_cfg.tournament_races = n > kMostRaces ? kFewestRaces : n < kFewestRaces ? kMostRaces : n;
    SW(value, (u32)g_cfg.tournament_races);
    pc_config_save();
    answer(c, true);
}

// (this, the value, the row's value text). Track Selection's values are 0 and 1, Races' from three up; its text is a number, as Opponents' is.
void HOOK_RefreshTrackSetting__18RaceSetupBaseClassii(Ctx &c, void (*orig)(Ctx &))
{
    const u32 value = c.r[5].w[0], screen = LW(c.r[4].w[0]), item = c.r[6].w[0];
    if (value < (u32)kFewestRaces || value > (u32)kMostRaces) {
        orig(c);
        return;
    }
    g_pc_ctx = &c;
    static u32 number;
    if (!number) {
        number = pc_keep(4);
        memcpy(host(number), "%d", 3);
    }
    pc_call(FlailerSetLanguageID, screen, item, 0);
    pc_call(FlailerPrintf, screen, item, number, value);
}

// ---- Single Race's setup: Opponents by one ----------------------------------------------------------------------------------------

// (this, -1 or 1, where the value is)
void HOOK_MaybeChangeOpponentGrid__18RaceSetupBaseClassiPi(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_cfg.more_challenge_modes) {
        orig(c);
        return;
    }
    const u32 value = c.r[6].w[0];
    const Grid g = grid();
    int n = opponents(LW(value)) + (int)c.r[5].w[0];
    if (n > g.full) n = g.fewest;
    if (n < g.fewest) n = g.full;
    const bool between = n > g.fewest && n < g.full;
    *g.between = between ? n : 0;
    SW(value, between || n == g.full ? GRID_FULL : n ? GRID_ONE : GRID_NONE);
    pc_config_save();
    answer(c, true);
}

// (this, the value, the row's value text). The numbers are written by Knockout's row Opponents, "One" among them as 1; None and Full Grid
// stay the game's words.
void HOOK_RefreshOpponentGrid__18RaceSetupBaseClassii(Ctx &c, void (*orig)(Ctx &))
{
    const u32 value = c.r[5].w[0];
    const int n = opponents(value);
    if (!g_cfg.more_challenge_modes || value == GRID_NONE || n == grid().full) {
        orig(c);
        return;
    }
    g_pc_ctx = &c;
    pc_call(RefreshNumOpponents, c.r[4].w[0], (u32)n, c.r[6].w[0]);
}

// The race's parameters from the setups: with a number between, the full grid's count and the players' places behind it are that number's
void HOOK_SetupRaceParametersAfterRaceSetup__16FrontendDatabase(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    const bool alone = LW(kNumPlayers) == 1, police = LW(kMenuPolice) != 0;
    if (!g_cfg.more_challenge_modes || LW(kGameType) != SINGLE_RACE || (police && !alone)) return;
    const u32 saved = LW(police ? kGridCops : kGrid);
    if (saved != GRID_FULL) return;
    const int n = opponents(saved);
    SW(kNumOpponents, (u32)n);
    SB(kStartPosition, (u8)(n + 1));
    SB(kStartPosition + 1, (u8)(n + 2));
}

// ---- the track and the start ------------------------------------------------------------------------------------------------------

// a Time Trial is for laps, a Delivery for the tracks with an end
bool challenge_modes_no_track(Ctx &c, int track)
{
    const Mode mode = chosen(LW(kGameType));
    if (mode != TIME_TRIAL && mode != DELIVERY) return false;
    g_pc_ctx = &c;
    const u32 info = pc_call(GetTrackInfo, (u32)track);
    return info && (LB(info + 67) != 0) != (mode == DELIVERY);
}

// The track screen has filled in the parameters as for Free Run or Knockout
void challenge_modes_start(Ctx &c)
{
    const Mode mode = LW(kBeACop) ? NONE : chosen(LW(kGameType));
    const bool alone = LW(kNumPlayers) == 1;
    if (g_cfg.more_challenge_modes && LW(kGameType) == SINGLE_RACE)
        fprintf(stderr, "challenge modes: Single Race, %d opponents, the player starts from place %d\n", (int)LW(kNumOpponents), (int)(s8)LB(kStartPosition));
    if (mode == NONE) return;
    g_pc_ctx = &c;
    if (mode == TOURNAMENT) {
        SW(kRaceType, RACE_TOURNAMENT);
        if (alone) objective(TEXT_OR_BETTER, pc_call(GetTranslatedString, (u32)TEXT_3RD), 0);
        fprintf(stderr, "challenge modes: Tournament, %d races, %d players\n", races(), (int)LW(kNumPlayers));
        return;
    }
    if (!alone || (LW(kPoint2Point) != 0) != (mode == DELIVERY)) return;        // (not that kind of track after all: a Free Run it is)
    const int track = (int)LW(kTrack), car_class = player_car_class(), skill = (int)LW(kSkillLevel);
    const int seconds = target_seconds(track, LW(kReverse) != 0, car_class, skill);
    if (!seconds) return;
    if (mode == TIME_TRIAL) SW(kRaceType, RACE_TIME_TRIAL);
    SW(kLaps, mode == TIME_TRIAL ? (u32)kLapsAllowed : 1);
    SW(kTargetTime, (u32)seconds * 4000);                                       // (Timer: 4000 to a second)
    objective(mode == TIME_TRIAL ? TEXT_LAP_TARGET : TEXT_DELIVERY_TARGET, (u32)seconds / 60, (u32)seconds % 60);
    fprintf(stderr, "challenge modes: %s, track %d%s, car class %d, skill %d: %d:%02d\n", mode == TIME_TRIAL ? "Time Trial" : "Delivery", track,
            LW(kReverse) ? " reverse" : "", car_class, skill, seconds / 60, seconds % 60);
}

// Knockout's tracks at random: one a race, and Knockout has a race less than there are cars. They are drawn without putting back from the
// open tracks, each direction and time of day by itself, with nobody looking whether any is left; a series that wants more than there are
// begins them again.
void HOOK_PickRandomTracksForChallengeKnockout__16FrontendDatabase(Ctx &c, void (*orig)(Ctx &))
{
    if (chosen(LW(kGameType)) != TOURNAMENT) {
        orig(c);
        return;
    }
    g_pc_ctx = &c;
    int open = 0;
    for (int i = 0; i <= (s32)LW(kHighestTrack); i++) {
        const u32 info = pc_call(GetTrackInfo, (u32)i);
        if (!info) continue;
        const u32 route = (u32)(s32)(s8)LB(info + 66);
        for (u32 reverse = 0; reverse < 2; reverse++) open += (pc_call(IsTrackUnlocked, route, reverse) & 0xff) != 0;
    }
    const int wanted = races(), drawn = wanted < open ? wanted : open > 0 ? open : 1;
    SH(kNumTracks, (u16)drawn);
    orig(c);
    for (int i = drawn; i < wanted; i++) SW(kTracks + 4 * i, LW(kTracks + 4 * (i % drawn)));
    SH(kNumTracks, (u16)wanted);
}

// the event Knockout makes for its series, as a Tournament's
void HOOK_SetupFakeRaceEventForChallengeKnockout__16FrontendDatabase(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    if (chosen(LW(kGameType)) != TOURNAMENT) return;
    if (LW(kTrackSelection) == 1)
        for (int i = 1; i < kMostRaces; i++) SW(kTracks + 4 * i, LW(kTracks));
    SH(kNumTracks, (u16)races());
    SH(kType, EVENT_TOURNAMENT);
    SW(kGoal + 4, (u32)kGoalRank);                          // (its kind, a place, is there already)
    memset(host(kOldState), 0, 16);                         // nobody's points; StartRace then resets the state as it does the career's
}

// The next race's starting places are by the points. The game gives them to the drivers and to player 1; its events are for one player, so
// the second one's is left out.
void HOOK_SetupNextRace__9RaceEvent(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    if (race_mode() != TOURNAMENT || LW(kNumPlayers) != 2 || !c.r[2].w[0]) return;
    g_pc_ctx = &c;
    SB(kStartPosition + 1, (u8)pc_call(RacerRank, LW(kState), 1));
}

// ---- the screens before and after a race -------------------------------------------------------------------------------------------

// the drivers' list before the start: the points, not who is out of the Knockout
void HOOK_RaceKnockoutInfoShouldBeDisplayed__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (race_mode() == TOURNAMENT) answer(c, false);
    else orig(c);
}
void HOOK_TournamentStandingsShouldBeDisplayed__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (race_mode() == TOURNAMENT) answer(c, true);
    else orig(c);
}

// The words on the finish line. A Delivery's, "You recorded a time of", is asked for by the career's event; for a race of one car the game
// has "You finished in 1st place" else.
void HOOK_FillInRaceOverMessages__6Player(Ctx &c, void (*orig)(Ctx &))
{
    if (lan_finish_words(c, orig)) return;
    if (race_mode() != DELIVERY) {
        orig(c);
        return;
    }
    const u32 game = LW(kGameType);
    const u16 type = LH(kType);
    SW(kGameType, KNOCKOUT);                                // a game type that has an event
    SH(kType, EVENT_DELIVERY);
    orig(c);
    SW(kGameType, game);
    SH(kType, type);
}

// the screens after the finish, each asked for once as they are put together
void HOOK_ShouldSeeRaceResultsScreen__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (race_mode() == DELIVERY) answer(c, true);
    else orig(c);
}
void HOOK_ShouldSeeTourney__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (race_mode() == TOURNAMENT) answer(c, true);
    else orig(c);
}
void HOOK_ShouldSeeBestLap__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (race_mode() == TIME_TRIAL) answer(c, true);
    else orig(c);
}
void HOOK_ShouldSeeBestTotalTimes__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (race_mode() == DELIVERY) answer(c, true);
    else orig(c);
}

// The verdict, one player's: after the race against the clock, and after a Tournament's last one
void HOOK_ShouldSeeEventRewardScreen__Fv(Ctx &c, void (*orig)(Ctx &))
{
    const Mode mode = race_mode();
    if (mode == NONE || LW(kNumPlayers) != 1) {
        orig(c);
        return;
    }
    if (mode != TOURNAMENT && !judge_time(mode)) {
        answer(c, false);
        return;
    }
    g_pc_ctx = &c;
    answer(c, pc_call(GetStatus, kEvent) >= PASSED_OR_FAILED);
}

// its heading: the mode's name, where the game writes its event's number
void HOOK___17EventRewardScreeni(Ctx &c, void (*orig)(Ctx &))
{
    const Mode mode = race_mode();
    const u32 screen = c.r[5].w[0];
    if (mode == TIME_TRIAL || mode == DELIVERY) judge_time(mode);
    orig(c);
    if (mode == NONE) return;
    g_pc_ctx = &c;
    pc_call(FlailerSetLanguageID, screen, kEventTitle, (u32)mode_name(mode));
}
