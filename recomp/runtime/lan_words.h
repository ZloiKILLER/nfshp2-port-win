// What a LAN race says in words, worked out from the client's view (lan_client.h): the line that stays while it is so, over the pages, the loading
// screen and the race alike (pcmenu.cpp draws it by the game's own interface), and an open session's words in the list. No state in here.
#pragma once
#include <string>
#include <vector>

#include "lan_client.h"

// seconds until then, the one that has begun too
inline int lan_seconds(int64_t until, int64_t now) { return until > now ? (int)((until - now + 999) / 1000) : 0; }

// "Waiting for Boris, Anna to load (2 / 4)", as many names as there is room for
inline std::string lan_who_loads(const LanView &v)
{
    std::vector<std::string> names;
    int in = 0, all = 0;
    for (const LanSeat &s : v.room.seats) {
        if (s.slot < 0 || s.bot || !(v.racers >> s.slot & 1)) continue;
        all++;
        if (s.loaded) in++;
        else names.push_back(s.name);
    }
    if (names.empty()) return "";
    std::string who = names[0];
    for (size_t i = 1; i < names.size(); i++) who += ", " + names[i];
    if (who.size() > 30) who = std::to_string(names.size()) + " players";
    return "Waiting for " + who + " to load (" + std::to_string(in) + " / " + std::to_string(all) + ")";
}

// the line; "": there is nothing to say
inline std::string lan_line(const LanView &v, int64_t now)
{
    const LanRoom &r = v.room;
    if (v.lost) return "Connection lost: getting you back in...";
    if (v.lights_until > now && v.game >= LAN_LOADED && v.game <= LAN_DRIVES) return "Everyone is in: the race starts!";
    if (!r.in) return "";
    const LanSeat *me = r.mine();
    const std::string kind = lan_kind_name(r.rules.kind);
    const bool out = r.round && r.rules.kind == LAN_KNOCKOUT && (!me || me->part == LAN_IS_OUT);
    if (r.phase == LAN_OPEN) {
        if (const int left = lan_seconds(r.start_at, now)) {
            const std::string race = r.round ? "Race " + std::to_string(r.round) + " of " + std::to_string(r.rounds) : "The race";
            return race + " starts in " + std::to_string(left) + " s" + (me && !out && !r.hosts && !me->ready ? ": you are not ready" : "");
        }
        if (!v.at_pages || r.taken < 2) return "";
        int here = 0;
        for (const LanSeat &s : r.seats) {
            if (s.slot < 0 || s.bot) continue;
            if (s.host && !s.here) return "Waiting for the host: still at the race's results";
            here += s.here;
        }
        if (here < r.taken) return "Waiting for " + std::to_string(r.taken - here) + (r.taken - here == 1 ? " player" : " players") + ": still at the race's results";
        return out ? "The " + kind + " goes on: you race again after it" : "";
    }
    if (out) return "The " + kind + " goes on: you race again after it";
    if (r.slot < 0) return "A race is on: you are in the next one";
    if (r.phase == LAN_LOADING && v.racing && (v.game == LAN_LOADS || v.game == LAN_LOADED)) return lan_who_loads(v);
    if (r.phase == LAN_RACING && v.game == LAN_AT_MENUS && v.at_pages) return "The race goes on: the lobby opens as it ends";
    return "";
}

// "(password) (racing) Anna's race"
inline std::string lan_race_title(const LanCard &c)
{
    return std::string(c.locked ? "(password) " : "") + (c.phase != LAN_OPEN ? "(racing) " : "") + c.session;
}
inline std::string lan_count(uint32_t n, const char *one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); }
// "Outback (rev), 3 laps", "5 races, the first on Outback"
inline std::string lan_race_road(const LanCard &c)
{
    const std::string track = c.track + (c.rev ? " (rev)" : "");
    if (lan_series(c.kind)) return (c.kind == LAN_TOURNAMENT ? lan_count(c.races, "race") + ", the first on " : "the first race on ") + track;
    return track + (lan_free_laps(c.kind) ? ", " + lan_count(c.laps, "lap") : "");
}
// "Outback (rev), 3 laps, 2/8", and of another kind than a Single Race its name in place of the track
inline std::string lan_race_details(const LanCard &c)
{
    return (c.kind == LAN_SINGLE ? lan_race_road(c) : std::string(lan_kind_name(c.kind))) + ", " + std::to_string(c.players) + "/" + std::to_string(c.most);
}
