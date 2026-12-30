// The LAN race this computer is in, for the files that make it up: lan_race.cpp loads it, starts it, steps it and leaves it; lan_results.cpp has the
// line and what comes after; lan_bots.cpp the computer's racers; lan_cop.cpp Be the Cop; lan_police.cpp the police cars that nobody plays, of any other
// race; lan_rules.cpp what such a race does not have; lan_cars.cpp the others' cars; lan_hub.cpp the connection and the words.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "car_messages.h"
#include "lan.h"
#include "lan_client.h"

struct LanRacer {
    bool in = false, left = false;              // left: its car is the computer's
    bool bot = false;                           // a racer of the computer's from the beginning (lan_bots.cpp)
    std::string name, car;                      // as the race began: the lobby closes its ranks later, and the results are still up
    uint32_t finish = 0;                        // as its own game says it, or the one that drives it, 4000 to a second, or how else it ended (lan_kinds.h); 0: on the road
    uint32_t progress = 0;                      // how far they came, laps by 1/1000
    std::vector<float> laps;                    // Lap Knockout: the race's time at the end of each of theirs, ms
    bool gone = false;                          // its car is not on the road any more (lan_vanish)
    bool home() const { return lan_home(finish); }
    bool racing() const { return in && !left && !finish; }
};
struct LanRace {
    LanGame state = LAN_AT_MENUS;
    TellRace told;                              // what its host said
    LanRacer racers[kLanSeats];                 // by slot; ours is in here too, once its finish is said
    uint32_t object = 0;                        // the game's Race
    int64_t lights_at = 0;                      // lan_now() as we started
};
extern LanRace g_lan;
// eRaceFinishReason
enum : uint32_t { FINISH_NORMAL = 1, FINISH_ARRESTED = 2, FINISH_KNOCKED_OUT = 3, FINISH_COP_WON = 4, FINISH_COP_LOST = 5 };

inline bool lan_between(LanGame first, LanGame last) { return g_lan.state >= first && g_lan.state <= last; }
inline bool lan_mod(uint32_t mod) { return lan_race() && (g_lan.told.rules.mods & mod); }
inline LanRacer &lan_me() { return g_lan.racers[g_lan.told.slot & 7]; }
inline uint32_t lan_kind() { return g_lan.told.rules.kind; }
// Be the Cop: whose slots are the police's
inline bool lan_is_cop(int slot) { return lan_race() && slot >= 0 && (g_lan.told.police >> slot & 1); }
inline bool lan_be_the_cop() { return lan_race() && g_lan.told.police; }
inline bool lan_we_are_the_cop() { return lan_is_cop(g_lan.told.slot); }

// ---- lan_race.cpp
void lan_to(LanGame state);
int lan_slot_of_driver(uint32_t driver);        // a DriverInfo of the race's list: whose it is, -1 nobody's
struct LanRacingCar {
    uint32_t at, car;                           // RacingCar, its Car
    int slot;
};
std::vector<LanRacingCar> lan_racing_cars(uint32_t race);
void lan_race_frame(const std::string &screen); // each frame
void lan_race_pad(const std::string &screen, uint16_t &buttons, uint8_t *pressure);
void lan_race_menus();                          // the menus' frame: a race the host has started is loaded from here
std::string lan_going_back();                   // the line about it, over the results; "": none

// ---- lan_bots.cpp
struct LanRide;
void lan_bots_begin();                          // a race loads
void lan_bots_start(bool ours);                 // StartRace, of ours or any other: how good they are, and whether they keep to the players
void lan_bots_step();                           // before the world's step: whose game drives them
bool lan_our_bot(int slot);                     // it is one of them, and that is ours
bool lan_the_last_player();                     // nobody else's game has its world any more
void lan_say_of(int slot, const void *message, size_t n);       // a racer's message to the others: ours, or a computer's
LanRide lan_bot_ride(int slot);                 // its car

// ---- lan_results.cpp
void lan_results_memory();                      // once, as the menus are made
void lan_results_begin();                       // a race loads
void lan_results_end();
void lan_results_frame(const std::string &screen);
void lan_results_step();                        // after the world's step
void lan_finish_came(int slot, uint32_t finish, uint32_t progress);             // another player's, or a computer racer's: of those the first word counts
void lan_bot_done(int slot, uint32_t finish, uint32_t progress);                // a computer racer's, and it is ours to tell the others
void lan_bot_arrested(int slot);                // by our player, the cop: ours to tell too, whoever drives it
void lan_finish_the_bots();                     // no player is on the road any more: how the race ends for the computer's
void lan_laps_came(int slot, const uint8_t *m, size_t n);                       // MSG_LAPS
void lan_we_are_out(uint32_t finish, uint32_t reason);                          // ours ends here: kKnockedOut and the rest, Race::FinishCar's reason
void lan_vanish(int slot, uint32_t reason);     // another's does: the car blinks and is gone
void lan_finish_car(uint32_t car, uint32_t place, bool blink, uint32_t reason); // Race::FinishCar, by our word
std::string lan_time_left();                    // the line about the time to finish; "": none
void lan_no_time_left();                        // the others are gone
std::string lan_racer_name(int slot);           // "A player" when it has none

// ---- lan_cop.cpp
void lan_cop_begin();                           // a race loads
void lan_cop_start(uint32_t parameters);        // StartRace: the game's own Be the Cop, for who is the police
void lan_cop_lights();                          // the lights: its clock is set
void lan_cop_step(float now);                   // after the world's step, race time in ms
void lan_cop_came(int from, const uint8_t *m, size_t n);        // MSG_COP
void lan_cop_lets_go(uint32_t car);             // we are the police, and this one is not to be chased any more
void lan_cop_arrest_by_the_other();             // the other cop's: it counts for us too
void lan_no_racers(uint32_t race);              // the cars of the police are no racers, but our own

// ---- lan_police.cpp
void lan_police_begin(int players);             // a race loads
void lan_police_end();
void lan_police_start(uint32_t parameters);     // StartRace: how much police there is, or none
bool lan_police();                              // the race has some
void lan_police_before();                       // before the world's step
void lan_police_step();                         // and after it
void lan_police_say(const float *times);        // where ours are
void lan_police_came(int from, const uint8_t *m, size_t n, double arrived);     // MSG_POLICE
bool lan_police_holds(int slot);                // our police gives this one a ticket, or arrests them
inline bool lan_police_holds_us() { return lan_police_holds(g_lan.told.slot); }
void lan_police_lets_go(int slot);              // it is not to be chased by ours any more
bool lan_police_officer(uint32_t manager, uint32_t pursuit);                    // there is somebody to do it

// ---- lan_rules.cpp
void lan_lend_options(bool ours);               // StartRace is about to copy the profile's options, for a race of ours or another
void lan_options_back();
bool lan_own_extreme();                         // the player's own handling, in the profile
void lan_own_extreme(bool on);
bool lan_paused();                              // our pause menu is up

// ---- lan_menu.cpp
void lan_race_over();                           // we are out of it: to the lobby's page, once the menus are up

// ---- lan_hub.cpp
void lan_say(const void *message, size_t n);    // to the others (car_messages.h)
void lan_news(const std::string &text);         // under the mirror for 5 s: "name\x03what"
