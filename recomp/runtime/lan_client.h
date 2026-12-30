// This computer's part in the LAN's races (Multiplayer > LAN): it looks for the open ones, is in one of them, ours included (its server is in our own
// game then, lan_server.h), and carries the cars' messages of the race. The game calls it straight from its own thread, and no call waits for the
// network: the thread in here listens, and does what time brings.
//
// What the game sees is a LanView, a copy it takes when there is a new one (look), and what happens to a race, once and in order (next).
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "lan_msg.h"

struct LanSetup {
    uint16_t port = 20362;                      // TCP and UDP, of who hosts
    bool here = false;                          // only this computer (tests)
    std::string fit;                            // what the games must have alike: a race with another one is shown and not joined
    std::string pid;                            // this install's id
    int hold_ms = 10000, load_ms = 60000;       // lan_server.h
    int away_ms = 180000;                       // in an open lobby with no input this long: not ready, "Away"
};

enum LanGame { LAN_AT_MENUS = 0, LAN_LOADS, LAN_LOADED, LAN_DRIVES, LAN_FINISHED, LAN_ALONE };       // our game now. ALONE: the race is over, and our game is on its way out of it

struct LanRoom {                                // the lobby we are in, as its host tells it
    bool in = false;
    std::string id, host;
    LanRules rules;
    uint32_t phase = LAN_OPEN, race = 0;
    uint32_t round = 0, rounds = 0;             // of a series that has begun: its race that is on, or comes; 0: none has
    int slot = -1;                              // ours; -1: we wait for the next race
    bool hosts = false;                         // we are the host
    int64_t start_at = 0;                       // when the race is to start (lan_now), 0: no start is due
    LanSeat seats[kLanSeats];                   // by slot; slot -1 in one that is empty
    int taken = 0, bots = 0;                    // how many a player has, and how many the computer's racers
    std::vector<std::string> waiting;
    const LanSeat *mine() const { return slot >= 0 && slot < kLanSeats && seats[slot].slot >= 0 ? &seats[slot] : nullptr; }
};
struct LanOpenRace {
    LanCard card;
    std::string unfit;
};
struct LanView {
    enum { OFF, TRYING, ON } link = OFF;
    std::string me, status;                     // our name; a line about the connection
    std::vector<LanOpenRace> races;
    std::string address_word;                   // LanFinder::address_word
    LanRoom room;
    // the race
    LanGame game = LAN_AT_MENUS;
    bool racing = false, lost = false;          // one the host started, until it is over for us; our connection is broken, the place still kept
    uint32_t racers = 0, left = 0, done = 0;    // its slots, a bit each, who of them left, and whose race is over
    int64_t lights_until = 0;                   // "the race starts" is said until then
    bool at_pages = false;
};
// something to say once, "name\x03what" or the words alone (race_notices.h)
struct LanNote {
    enum What { PAGES, LATER, ALERT, RACE, QUIET } what = PAGES;       // on the pages; there too, but after the race that is on; in a window that the
    std::string text;                           // player closes; over the race; only in the log: another word on the screen says it
};
struct LanEvent {
    enum What { RACE, LIGHTS, STOP } what;      // load this race; go; it is over for everybody, or for us
    TellRace race;
};
int64_t lan_now();                              // ms, the clock of the times above
double lan_now_ms();                            // the same one, not in whole ms

struct LanCarSaid {
    std::string message;                        // [whose slot][message]
    double at = 0;                              // when it came, lan_now_ms
};

class LanClient {
public:
    explicit LanClient(const LanSetup &setup);
    ~LanClient();
    void open();                                // look for races from now on,
    void close();                               // until this, which leaves the one we are in

    // ---- the player's
    void name(const std::string &text);         // from the next race on
    void address(const std::string &text);      // LanFinder::address
    void host(const LanRules &rules, const std::string &password);
    void enter(const std::string &race, const std::string &password);
    void leave();
    void ready(bool yes);
    void car(const std::string &text);
    void change(const std::function<void(LanRules &)> &how);        // the host's: the lobby's rules
    void start();                               // the host's: in 10 s, or not after all
    void enough();                              // the host's: the series ends here
    void remove(int slot);                      // the host's
    void touched();                             // the player did something

    // ---- the game's
    void at(LanGame state, bool at_pages);      // where it is now, any time
    void done(uint32_t finish, uint32_t progress, bool quit);       // our race is over: LanOutcome's words (lan_kinds.h)
    void bot_done(int slot, uint32_t finish, uint32_t progress);    // and that of a computer racer that our game drives
    void send(const void *message, size_t n);   // to the others of the race (lan_cars.h)

    bool look(LanView &view);                   // true: a new one
    bool next(LanEvent &event);
    bool next(LanNote &note);
    bool next(LanCarSaid &said);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
