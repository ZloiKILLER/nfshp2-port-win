// The kinds of a LAN race and their rules, as the game has them (its menus' SelectTrack, Race::Update, the tournaments' points): how many laps, on which
// tracks, who is out and in which order they come in. Only numbers in here: the host's server (lan_server.cpp), the pages (lan_menu.cpp) and the race
// (lan_results.cpp) ask the same functions, so that every game of a race says the same.
#pragma once
#include <algorithm>
#include <cstdint>
#include <tuple>
#include <vector>

enum LanKind : uint32_t { LAN_SINGLE = 0, LAN_HOT_PURSUIT, LAN_COP, LAN_KNOCKOUT, LAN_LAP_KNOCKOUT, LAN_TOURNAMENT, LAN_KINDS };
inline const char *lan_kind_name(uint32_t kind)
{
    static const char *const kNames[] = {"Single Race", "Hot Pursuit", "Be the Cop", "Knockout", "Lap Knockout", "Tournament"};
    return kNames[kind < LAN_KINDS ? kind : 0];
}
// several races one after another
inline bool lan_series(uint32_t kind) { return kind == LAN_KNOCKOUT || kind == LAN_TOURNAMENT; }
// goes round and round: not on a track from one place to another
inline bool lan_circuits_only(uint32_t kind) { return kind == LAN_COP || kind == LAN_LAP_KNOCKOUT; }

const uint32_t kLanFewestRaces = 3, kLanMostRaces = 8, kLanMostLaps = 8;
// The game has eight places for racers and police together. Hot Pursuit: two at the least are police cars (lan_police.h). Be the Cop: the game keeps one of
// its own beside the players'
inline uint32_t lan_most_players(uint32_t kind) { return kind == LAN_HOT_PURSUIT ? 6 : kind == LAN_COP ? 7 : 8; }
// How many of them may be the computer's: a race has two players at least
inline uint32_t lan_most_bots(uint32_t kind) { return lan_most_players(kind) - 2; }
// the players choose the laps
inline bool lan_free_laps(uint32_t kind) { return kind == LAN_SINGLE || kind == LAN_HOT_PURSUIT || kind == LAN_COP; }
// and whether police cars chase them
inline bool lan_free_police(uint32_t kind) { return kind == LAN_KNOCKOUT || kind == LAN_LAP_KNOCKOUT || kind == LAN_TOURNAMENT; }
// Be the Cop: how many of this many, the computer's racers too, are the police. Two leave two racers to chase, or there is one
const uint32_t kLanMostCops = 2, kLanEnoughForTwoCops = 4;
inline uint32_t lan_cops(uint32_t chosen, uint32_t players) { return chosen >= 2 && players >= kLanEnoughForTwoCops ? 2 : 1; }
// the laps of a race that this many drive
inline uint32_t lan_laps(uint32_t kind, uint32_t chosen, uint32_t racers, bool point_to_point)
{
    if (kind == LAN_LAP_KNOCKOUT) return std::max(racers, 2u) - 1;
    if (lan_series(kind)) return point_to_point ? 1 : 2;
    return chosen;
}
// the races of a series that this many begin
inline uint32_t lan_rounds(uint32_t kind, uint32_t races, uint32_t players)
{
    return kind == LAN_TOURNAMENT ? std::clamp(races, kLanFewestRaces, kLanMostRaces) : kind == LAN_KNOCKOUT ? std::max(players, 2u) - 1 : 1;
}
// Tournament: for the place in one race, from 1
inline uint32_t lan_points(uint32_t place)
{
    static const uint32_t kPoints[] = {10, 6, 4, 3, 2, 1, 0, 0};
    return place >= 1 && place <= 8 ? kPoints[place - 1] : 0;
}

// ---- how a race ended for a player: the finish's word (car_messages.h, MSG_FINISH), 4000 to a second, or one of these
const uint32_t kTimeRanOut = 0xFFFFFFFFu, kKnockedOut = 0xFFFFFFFEu, kArrested = 0xFFFFFFFDu, kCopIsDone = 0xFFFFFFFCu;
inline bool lan_home(uint32_t finish) { return finish && finish < kCopIsDone; }
struct LanOutcome {
    uint32_t finish = 0;                        // 0: still on the road, or never heard
    uint32_t progress = 0;                      // how far they came: laps by 1/1000
    bool left = false;
};
// who comes before whom: over the line, by the time; the others by how far they came; who left, last; the police's own player is no racer at all
inline std::tuple<int, uint32_t, uint32_t> lan_order(const LanOutcome &o)
{
    if (o.finish == kCopIsDone) return {3, 0, 0};
    if (lan_home(o.finish)) return {0, o.finish, 0};
    return {o.left ? 2 : 1, 0xFFFFFFFFu - o.progress, 0};
}

// ---- Lap Knockout: each lap one is out, the last to end it. As soon as all but so many are round it, whoever is not is out, wherever they are; and who
// did end it too, but later than those, is out as well: the others' times come a moment late.
// laps[slot]: the race's time at the end of each lap, ms, by that player's own clock. racers: how many began. now: our own clock.
// The lap that we are out in, 0: we are in.
inline uint32_t lan_lap_we_are_out(const std::vector<std::vector<float>> &laps, size_t me, uint32_t racers, float now)
{
    for (uint32_t lap = 1; lap < racers; lap++) {
        const bool done = laps[me].size() >= lap;
        const float ours = done ? laps[me][lap - 1] : now;
        uint32_t before = 0;
        for (size_t s = 0; s < laps.size(); s++) {
            if (s == me || laps[s].size() < lap) continue;
            const float theirs = laps[s][lap - 1];
            before += theirs < ours || (done && theirs == ours && s < me);
        }
        if (before >= racers - lap) return lap;
        if (!done) break;
    }
    return 0;
}
