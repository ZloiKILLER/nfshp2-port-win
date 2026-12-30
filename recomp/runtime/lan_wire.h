// What goes over the wire in a LAN race, between lan_server.cpp (in the game of who hosts) and lan_client.cpp (in every player's).
//
// TCP carries the lobby's messages (lan_msg.h), and what of a race must arrive (a finish, an arrest). A frame: 4 bytes of length, 1 of kind, then
// the data.
// UDP carries the cars' places, 30 a second from each player: one that is lost is not waited for, the next one is newer. Where UDP does not get
// through, they go by TCP. It is also how a guest finds the races: it asks everybody on the network, and who hosts answers.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// Counts up when an older game could not race with this one: the lobby's messages, a car's state (lan_cars.cpp, send_state), or the race's rules
const int kLanProtocol = 12;

const uint32_t kLanMagic = 0x4C32504Eu;     // "NP2L"
const size_t kLanKey = 8;                   // a player's own number, told by TCP: who sends a car's place, and that the host sent it
const size_t kLanPacket = 1200;             // goes through any network whole
const size_t kLanFrame = 65536;
const size_t kLanState = 255;               // the most a car's message may be

enum LanFrameKind : uint8_t {
    LAN_WORD = 1,                           // lan_msg.h: [which][its fields]
    LAN_CAR,                                // to the host [message], from it [slot][message]
    LAN_BEAT,                               // from a player while UDP does not get through, and straight back: TCP does
    LAN_WHO,                                // who hosts? From who has the address, where UDP may not get through (LAN_ASK)
    LAN_RACE,                               // I do: a LanCard, one race each; empty: that was all
};
enum LanPacketKind : uint8_t {
    LAN_ASK = 1,                            // who hosts? [protocol]
    LAN_HERE,                               // I do: a LanCard
    LAN_KNOCK,                              // [key][1: your packets reach me]: a player keeps the way open
    LAN_KNOCKED,                            // [key]
    LAN_PLACE,                              // [key][1: your packets reach me][message]
    LAN_PLACE_OF,                           // [key][slot][message]
};

inline std::string lan_packet(LanPacketKind kind, const std::string &data)
{
    std::string p((const char *)&kLanMagic, 4);
    p += (char)kind;
    return p + data;
}
inline bool lan_is_packet(const uint8_t *p, size_t n) { return n >= 5 && !memcmp(p, &kLanMagic, 4); }

inline std::string lan_frame(LanFrameKind kind, const void *data, size_t n)
{
    const uint32_t len = (uint32_t)n;
    std::string f((const char *)&len, 4);
    f += (char)kind;
    f.append((const char *)data, n);
    return f;
}
// takes the next whole frame off the front of what has come: 1 there was one, 0 not yet, -1 it is no frame of ours
inline int lan_next_frame(std::string &in, uint8_t &kind, std::string &data)
{
    if (in.size() < 5) return 0;
    uint32_t n;
    memcpy(&n, in.data(), 4);
    if (n > kLanFrame) return -1;
    if (in.size() < 5 + (size_t)n) return 0;
    kind = (uint8_t)in[4];
    data.assign(in, 5, n);
    in.erase(0, 5 + (size_t)n);
    return 1;
}

// A computer racer has no game of its own: one of the players' says its messages, each with this before it: [8][the race seed's low byte][the racer's slot]
const uint8_t kLanBot = 8;
const size_t kLanBotHead = 3;
inline bool lan_of_bot(const uint8_t *m, size_t n) { return n > kLanBotHead && m[0] == kLanBot; }

// A message whose next one makes it worthless (the game's kinds: 1 a racer's car, car_messages.h MSG_STATE; 6 its cars of the traffic, lan_traffic.h; 7 its
// police cars, lan_police.h)
inline bool lan_is_place(const uint8_t *m, size_t n)
{
    const uint8_t kind = lan_of_bot(m, n) ? m[kLanBotHead] : n ? m[0] : 0;
    return kind == 1 || kind == 6 || kind == 7;
}

// The messages that have come at once by TCP, in their order. After it has stood still they are many: of each racer's places only the newest few are
// worth anything. `at`: where the message begins, after the slot if there is one.
inline void lan_newest_places(std::vector<std::string> &messages, size_t at)
{
    int places[9][256] = {};                    // by kind and slot; a computer racer's by its own
    for (size_t i = messages.size(); i-- > 0;) {
        if (messages[i].size() <= at) continue;
        const uint8_t *const m = (const uint8_t *)messages[i].data() + at;
        const size_t n = messages[i].size() - at;
        if (lan_is_place(m, n) && ++places[m[0]][lan_of_bot(m, n) ? m[2] : at ? (uint8_t)messages[i][0] : 0] > 4) messages.erase(messages.begin() + (ptrdiff_t)i);
    }
}

// What two games must have alike to race together (lan_race.cpp, lan_fit): "<protocol>:<the cars' table>:<tracks>", and this after it with Extras >
// Playable Traffic Cars on. The mod is the one difference a player can do something about, so it is told by its name
const char *const kFitTraffic = ":traffic";
// how the host's game differs from ours: a word or two for the list of races, "" if they race together
inline std::string lan_unfit(const std::string &host, const std::string &ours)
{
    if (host == ours) return "";
    if (host == ours + kFitTraffic) return "Traffic Cars mod";
    if (host + kFitTraffic == ours) return "no Traffic Cars mod";
    return "another game version";
}
// and what to do about it ("" of a race that fits)
inline std::string lan_unfit_words(const std::string &unfit)
{
    if (unfit.empty()) return "";
    if (unfit == "Traffic Cars mod") return "The host has Playable Traffic Cars on (Extras): turn them on to join.";
    if (unfit == "no Traffic Cars mod") return "The host has Playable Traffic Cars off (Extras): turn them off to join.";
    return "The host has another version of the game, or other cars.";
}
