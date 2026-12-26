// Options > Extras > Any Lap Count: the track screen's lap window goes 1, 2, 3 ... 8 and round, where the game has 2, 4 and 8 alone
// (release repo issue 128; the user, 2026-12-27: "from 1 to 8"). Single Race, and You're the Cop for two: the modes with that window.
//
// Eight is as far as everything of the game's holds: a list of the best race times of its own for each of 1 to 8 laps, and a line for each
// lap on the screen of lap times. Nine laps have no list (their time would go among the times of one lap), a tenth lap has no line.
//
// With the row Off the window is the game's; a count of three, say, that the save still has becomes the game's first, 2.
#include "lap_count.h"
#include "pcconfig.h"
#include "pcmenu.h"

namespace {

const int kMostLaps = 8, kFirstLaps = 2;                    // (the second: DataSelectTrackScreen::InitWithDefaults)
bool games_own(int laps) { return laps == 2 || laps == 4 || laps == 8; }

// SelectTrackScreen
const u32 kChosenLaps = 8, kScreenHash = 20;
const u32 LAP_COUNT = 0x7e544804;                           // the window's number
const u32 PAD_LEFT = 6, PAD_RIGHT = 7;                      // ScreenMessage
// TrackRecordDisplayer, its list of tTotalTimeRecord (next, previous, laps, record), SelectableTrack, TrackInfo
const u32 kCurrentTrack = 4, kTotals = 12, kShown = 20, kTotalsCount = 24;
const u32 kNext = 0, kPrevious = 4, kLaps = 8, kRecord = 12, kNodeSize = 16;
const u32 kDirection = 12, kTrackInfo = 36, kTrackNumber = 65, kPoint2Point = 67;
// FrontendDatabase Fred, RaceParameters TheRaceParameters
const u32 kFred = 0x2fc050, kGameType = kFred + 0x1072c, kNumPlayers = kFred + 0x10734, kPlayer1 = kFred + 0x10738, kPlayer2 = kFred + 0x10e08;
const u32 kRacePoint2Point = 0x31a898 + 40, kRaceLaps = 0x31a898 + 44;
const u32 SINGLE_RACE = 3;
// the game's functions, and two of its strings
const u32 FlailerPrintf = 0x143e70, GetSelectedCarClass = 0x187970, GetBestTotalTimesTable = 0x186d98, DisplayBestTotal = 0x19f320, bMalloc = 0x2577c0;
const u32 kNumberText = 0x330c08, kNodeName = 0x2b55a0;     // "%d", "tTotalTimeRecord"

bool time_set(u32 packed) { return packed && packed != 0x7fffffff; }

}   // namespace

// the window opens
void HOOK_StartLapSelector__17SelectTrackScreen(Ctx &c, void (*orig)(Ctx &))
{
    const u32 chosen = c.r[4].w[0] + kChosenLaps;
    const int laps = (int)LW(chosen);
    if (g_cfg.any_lap_count ? laps < 1 || laps > kMostLaps : !games_own(laps)) SW(chosen, (u32)kFirstLaps);
    orig(c);
}

// Left and Right in it: the game's half or double with its sound and its flash, then the number is the next one. (The flash copies the
// number's text at every frame, so it has the new one.)
void HOOK_HandleLapSelection__17SelectTrackScreen13ScreenMessageP18ScreenCallbackData(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], message = c.r[5].w[0];
    const int step = message == PAD_LEFT ? -1 : message == PAD_RIGHT ? 1 : 0;
    if (!g_cfg.any_lap_count || !step) {
        orig(c);
        return;
    }
    const int laps = ((int)LW(self + kChosenLaps) + step + kMostLaps - 1) % kMostLaps + 1;
    orig(c);
    SW(self + kChosenLaps, (u32)laps);
    g_pc_ctx = &c;
    pc_call(FlailerPrintf, LW(self + kScreenHash), LAP_COUNT, kNumberText, (u32)laps);
}

// The track screen's Best Total Time shows by turns the best time for 1, 2, 4 and 8 laps, those there are: the other four go into its list,
// in their order. (The career has races of 3, 5 and 6 laps, whose times are in the lists already.)
void HOOK_SetCurrentTrack__20TrackRecordDisplayerP15SelectableTrack(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0], track = c.r[5].w[0], list = self + kTotals;
    const bool shown_already = LW(self + kCurrentTrack) == track;       // (the game leaves its list then)
    orig(c);
    const u32 info = LW(track + kTrackInfo);
    if (!g_cfg.any_lap_count || shown_already || LB(info + kPoint2Point)) return;
    g_pc_ctx = &c;
    int car_class = (int)pc_call(GetSelectedCarClass, kPlayer1);
    if (LW(kNumPlayers) == 2) {                             // the faster one's, as the game has it
        const int second = (int)pc_call(GetSelectedCarClass, kPlayer2);
        if (second < car_class) car_class = second;
    }
    u32 added = 0;
    for (const u32 laps : {3u, 5u, 6u, 7u}) {
        const u32 record = pc_call(GetBestTotalTimesTable, kFred, (u32)(s32)(s8)LB(info + kTrackNumber), (u32)car_class, LW(track + kDirection), laps);
        if (!time_set(LW(record))) continue;
        const u32 node = pc_call(bMalloc, kNodeSize, kNodeName, 0, 16);     // as the game makes its own; it frees them all alike
        if (!node) break;
        u32 after = LW(list + kNext);
        while (after != list && LW(after + kLaps) < laps) after = LW(after + kNext);
        const u32 before = LW(after + kPrevious);
        SW(node + kNext, after);
        SW(node + kPrevious, before);
        SW(node + kLaps, laps);
        SW(node + kRecord, record);
        SW(before + kNext, node);
        SW(after + kPrevious, node);
        added++;
    }
    if (!added) return;
    SW(self + kShown, LW(list + kNext));
    SW(self + kTotalsCount, LW(self + kTotalsCount) + added);
    pc_call(DisplayBestTotal, self);
}

// A point-to-point race of Single Race is given the lap count last chosen for a circuit. It is one run whatever the number is, but its time
// goes into that number's list: with a number the game does not have, into the list for 2, where it would go in a new save.
void lap_count_start()
{
    if (LW(kGameType) == SINGLE_RACE && LW(kRacePoint2Point) && !games_own((int)LW(kRaceLaps))) SW(kRaceLaps, (u32)kFirstLaps);
}
