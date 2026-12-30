// What a player's game and the host's say to each other in a LAN race, but for the cars (lan_wire.h). Each message is a struct that lists its own
// fields once, for writing and for reading alike (LanPut, LanGet), so the two cannot differ. Both sides are the same version of the port
// (kLanProtocol): a message is whole and in order, or it is none.
//
// What is read is not trusted: nothing past the end, lists and words of a limited length, and in no word a control character or a % (the game's text
// functions take that for a place to put something).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "lan_kinds.h"

const int kLanSeats = 8;                        // players in a race

class LanPut {
public:
    std::string bytes;
    void operator()(const uint32_t &v) { bytes.append((const char *)&v, 4); }
    void operator()(const int32_t &v) { bytes.append((const char *)&v, 4); }
    void operator()(const bool &v) { bytes += (char)(v ? 1 : 0); }
    void operator()(const std::string &v)
    {
        const size_t n = std::min<size_t>(v.size(), 255);
        bytes += (char)n;
        bytes.append(v, 0, n);
    }
    template <class T> void operator()(const std::vector<T> &v)
    {
        const size_t n = std::min<size_t>(v.size(), 32);
        bytes += (char)n;
        for (size_t i = 0; i < n; i++) const_cast<T &>(v[i]).fields(*this);
    }
};

class LanGet {
public:
    LanGet(const char *data, size_t n) : p(data), end(data + n) {}
    void operator()(uint32_t &v) { raw(&v, 4); }
    void operator()(int32_t &v) { raw(&v, 4); }
    void operator()(bool &v) { v = byte() == 1; }
    void operator()(std::string &v)
    {
        const size_t n = byte();
        v.assign(n, ' ');
        raw(&v[0], n);
        for (char &c : v) if ((uint8_t)c < 0x20 || c == 0x7F || c == '%') c = ' ';
    }
    template <class T> void operator()(std::vector<T> &v)
    {
        const size_t n = byte();
        if (n > 32) p = nullptr;
        v.clear();
        for (size_t i = 0; i < n && p; i++) v.emplace_back(), v.back().fields(*this);
    }
    bool whole() const { return p && p == end; }

private:
    const char *p, *end;                        // p null: it was none of ours
    uint8_t byte() { uint8_t b = 0; raw(&b, 1); return b; }
    void raw(void *to, size_t n)
    {
        if (!p || (size_t)(end - p) < n) { p = nullptr; memset(to, 0, n); return; }
        memcpy(to, p, n);
        p += n;
    }
};

template <class T> std::string lan_pack(const T &m)
{
    LanPut put;
    const_cast<T &>(m).fields(put);
    return put.bytes;
}
template <class T> bool lan_unpack(const char *data, size_t n, T &m)
{
    LanGet get(data, n);
    m.fields(get);
    return get.whole();
}

// ---- what a race is made of ----------------------------------------------------------------------------------------------------------------------
// one race of a series (lan_kinds.h)
struct LanStop {
    std::string track;
    uint32_t tn = 0;
    bool rev = false, there = false;            // there: from one place to another, not round
    template <class W> void fields(W &w) { w(track), w(tn), w(rev), w(there); }
};
// what its host sets, for everybody
struct LanRules {
    std::string session;                        // the name of all this
    std::string track, car_for_all;             // the track's name, for the others' screens; "t5": this car for everybody, "" each their own
    uint32_t kind = LAN_SINGLE;
    uint32_t tn = 0, laps = 2, most = kLanSeats, cls = 0, mods = 0, filter = 0;     // cls 0: any car; mods: race_mods.h
    uint32_t races = 4;                         // of a Tournament
    bool rev = false, there = false;            // there: as a stop's
    bool same = false;                          // a series: on the same track each time
    uint32_t cops = 1;                          // Be the Cop: how many players are the police (lan_cops)
    std::string cop, cop2;                      // and who; "" any of them
    uint32_t bots = 0, bot_skill = 1;           // computer racers, as many as there is room for; 0 to 2: Easy, Medium, Hard
    bool catch_up = true;                       // they wait for who is behind them, and catch up with who is ahead
    std::vector<LanStop> stops;                 // a series: its races' tracks, more than enough of them
    uint32_t edit = 0;                          // counts the host's changes: an answer to an older one is told from it
    template <class W> void fields(W &w)
    {
        w(session), w(track), w(car_for_all), w(kind), w(tn), w(laps), w(most), w(cls), w(mods), w(filter), w(races), w(rev), w(there), w(same), w(cops), w(cop), w(cop2), w(bots), w(bot_skill), w(catch_up), w(stops), w(edit);
    }
};
enum LanPart : uint32_t { LAN_RACES = 0, LAN_IS_OUT };                  // of a series, or of the race that is on
struct LanSeat {
    int32_t slot = -1;
    std::string name, car;                      // "t5s1": the car's type and its colour; "": Random
    bool ready = false, away = false, loaded = false, done = false;
    bool here = true;                           // at the lobby's pages: not at the last race's results
    bool host = false, bot = false;             // bot: the computer's, and no player at all
    uint32_t ping = 0, points = 0, part = LAN_RACES;        // points: a Tournament's
    template <class W> void fields(W &w) { w(slot), w(name), w(car), w(ready), w(away), w(loaded), w(done), w(here), w(host), w(bot), w(ping), w(points), w(part); }
};
struct LanName {
    std::string name;
    template <class W> void fields(W &w) { w(name); }
};
enum LanPhase : uint32_t { LAN_OPEN = 0, LAN_LOADING, LAN_RACING };     // the race's lobby is open; its players load; they race

// a race for the lists of who looks for one
struct LanCard {
    std::string id, fit, session, host, track;  // fit: what a game must be to race there (lan_unfit)
    uint32_t kind = LAN_SINGLE, laps = 0, races = 0, players = 0, bots = 0, most = 0, phase = LAN_OPEN;      // races: of a series
    bool rev = false, locked = false;
    template <class W> void fields(W &w)
    {
        w(id), w(fit), w(session), w(host), w(track), w(kind), w(laps), w(races), w(players), w(bots), w(most), w(phase), w(rev), w(locked);
    }
};

// ---- a player's game to the host's -----------------------------------------------------------------------------------------------------------------
enum LanAim : uint32_t { LAN_TO_OPEN = 1, LAN_TO_ENTER, LAN_TO_RETURN };
struct SayHello {                               // the first word: who we are and what for
    static const uint8_t kWord = 1;
    std::string fit, pid, name, car;
    uint32_t aim = 0;
    std::string ticket, password;               // the ticket: the server's own word to open, the race's id to enter, the place's to return
    LanRules rules;                             // of the race to open
    template <class W> void fields(W &w) { w(fit), w(pid), w(name), w(car), w(aim), w(ticket), w(password), rules.fields(w); }
};
struct SaySeat {                                // how it is with us in the lobby
    static const uint8_t kWord = 2;
    std::string car;
    bool ready = true, away = false, here = true;
    template <class W> void fields(W &w) { w(car), w(ready), w(away), w(here); }
    bool operator==(const SaySeat &o) const { return car == o.car && ready == o.ready && away == o.away && here == o.here; }
};
struct SayRules {                               // the host's
    static const uint8_t kWord = 3;
    LanRules rules;
    template <class W> void fields(W &w) { rules.fields(w); }
};
struct SayStart {                               // the host's: start, or not after all
    static const uint8_t kWord = 4;
    template <class W> void fields(W &) {}
};
struct SayRemove {                              // the host's. The name: the slots close up when somebody leaves
    static const uint8_t kWord = 5;
    int32_t slot = -1;
    std::string name;
    template <class W> void fields(W &w) { w(slot), w(name); }
};
struct SayLoaded {
    static const uint8_t kWord = 6;
    template <class W> void fields(W &) {}
};
struct SayDone {                                // our race is over: over the line, out of it, or left
    static const uint8_t kWord = 7;
    uint32_t finish = 0, progress = 0;          // LanOutcome's
    bool quit = false;
    template <class W> void fields(W &w) { w(finish), w(progress), w(quit); }
};
struct SayLeave {
    static const uint8_t kWord = 8;
    template <class W> void fields(W &) {}
};
struct SayPing {
    static const uint8_t kWord = 9;
    uint32_t n = 0, last = 0;                   // the last one's way there and back, ms
    template <class W> void fields(W &w) { w(n), w(last); }
};

struct SayEnough {                              // the host's: the series ends here
    static const uint8_t kWord = 10;
    template <class W> void fields(W &) {}
};

struct SayBotDone {                             // of who drives a computer racer (lan_race.cpp, lan_keeper): its race is over
    static const uint8_t kWord = 11;
    int32_t slot = -1;
    uint32_t finish = 0, progress = 0;          // LanOutcome's
    template <class W> void fields(W &w) { w(slot), w(finish), w(progress); }
};

// ---- the host's to a player's ----------------------------------------------------------------------------------------------------------------------
struct TellIn {                                 // the answer to a hello; the lobby follows
    static const uint8_t kWord = 33;
    std::string name, place;                    // as the others see us; what gives us our place back after a broken connection
    uint32_t hold_ms = 0, key[2] = {};          // so long it is kept; our packets' key (lan_wire.h)
    bool returned = false;
    template <class W> void fields(W &w) { w(name), w(place), w(hold_ms), w(key[0]), w(key[1]), w(returned); }
};
struct TellNo {                                 // the other answer to it
    static const uint8_t kWord = 34;
    std::string why;
    template <class W> void fields(W &w) { w(why); }
};
struct TellRoom {                               // the whole lobby, at each change
    static const uint8_t kWord = 35;
    std::string id, host;
    LanRules rules;
    uint32_t phase = LAN_OPEN, race = 0, start_in = 0;      // race: the number of the last one; start_in: ms, 0: no start is due
    uint32_t round = 0, rounds = 0;             // of a series that has begun: its race that is on, or comes; 0: none has
    int32_t slot = -1;                          // ours; -1: we wait for the next race
    bool hosts = false;                         // we are the host
    std::vector<LanSeat> seats;
    std::vector<LanName> waiting;
    template <class W> void fields(W &w)
    {
        w(id), w(host), rules.fields(w), w(phase), w(race), w(start_in), w(round), w(rounds), w(slot), w(hosts), w(seats), w(waiting);
    }
};
struct TellRace {                               // load it
    static const uint8_t kWord = 36;
    uint32_t race = 0, seed = 0, round = 0, rounds = 0;
    int32_t slot = -1;
    uint32_t police = 0;                        // Be the Cop: whose players are the police, a bit a slot
    LanRules rules;                             // of a series: with this race's own track and laps
    std::vector<LanSeat> seats;
    template <class W> void fields(W &w) { w(race), w(seed), w(round), w(rounds), w(slot), w(police), rules.fields(w), w(seats); }
};
struct TellLights {                             // everybody is in
    static const uint8_t kWord = 37;
    uint32_t in_ms = 0;
    template <class W> void fields(W &w) { w(in_ms); }
};
struct TellGone {                               // a player of this race is not in it any more
    static const uint8_t kWord = 38;
    int32_t slot = -1;
    std::string who, words;                     // "Boris", "left the race"
    template <class W> void fields(W &w) { w(slot), w(who), w(words); }
};
struct TellOut {                                // we are out of the lobby
    static const uint8_t kWord = 39;
    std::string words;
    template <class W> void fields(W &w) { w(words); }
};
struct TellStop {                               // our race is over, whether it loads or is on: we stay in the lobby
    static const uint8_t kWord = 40;
    std::string words, who;                     // as a note's
    template <class W> void fields(W &w) { w(words), w(who); }
};
struct TellNote {
    static const uint8_t kWord = 41;
    std::string words, who;                     // who: a player's name before the words, or none
    template <class W> void fields(W &w) { w(words), w(who); }
};
struct TellPong {
    static const uint8_t kWord = 42;
    uint32_t n = 0;
    template <class W> void fields(W &w) { w(n); }
};

template <class T> std::string lan_word(const T &m) { return (char)T::kWord + lan_pack(m); }
// is it this message?
template <class T> bool lan_is(const std::string &data, T &m)
{
    return !data.empty() && (uint8_t)data[0] == T::kWord && lan_unpack(data.data() + 1, data.size() - 1, m);
}
