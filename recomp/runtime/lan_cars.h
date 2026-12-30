// The others' cars in a LAN race, and the shared traffic and police: what the race (lan_race.cpp) tells them and asks of them. All on the game's thread.
#pragma once
#include <cstddef>
#include <cstdint>

#include "lan_traffic.h"

// a race loads: our slot, everybody's and the computer racers' (a bit each)
void lan_cars_begin(int slot, uint32_t slots, uint32_t bots, uint32_t seed, bool traffic);
void lan_cars_end();
void lan_cars_paint(int k, uint8_t skin);       // the k-th car of the traffic has this colour
void lan_cars_find();                           // our world is there: which of its cars shows whom
bool lan_cars_found();
uint32_t lan_car(int slot);                     // the car that shows this player, ours too; 0: none
int lan_slot_of_car(uint32_t car);              // -1: no player's

void lan_cars_go();                             // the lights: the race's time begins
bool lan_cars_gone();
float lan_race_ms();                            // that time; far below nought before it

// whose game drives the computer's racers from now on: its slot; -1: every game its own ones, there is nobody to say where they are
void lan_cars_keeper(int slot);

// what a player's game says, and when it came (lan_now_ms): where its car is, or a computer racer's; that it stands still for a moment, and its cars wait where
// they are
void lan_cars_state(int slot, int from, const uint8_t *m, size_t n, double arrived);
void lan_cars_wait(int from);
void lan_cars_traffic(int from, const uint8_t *m, size_t n, double arrived);
double lan_cars_times(int from, const uint8_t *m, double arrived);              // a message with places: its sender's clock is heard; the time of the places
bool lan_cars_plays(int slot);                  // another player's game drives their car: they are there, and heard

// a police car (lan_police.cpp): whose it is from now on, -1: our own game's, which moves it by itself; and where that one's game has it
void lan_cars_cop(int k, uint32_t car, int owner);
void lan_cars_cop_state(int k, const TrafficCar28 &c, double t);
TrafficCar28 lan_cars_packed(uint32_t car);     // a car as it is now
void lan_cars_left(int slot);                   // its player is gone: the computer drives it on
void lan_cars_out(int slot);                    // it is out of the race and vanishes: nobody moves it any more

void lan_cars_begins();                         // our world's step, first thing in it
void lan_cars_before(float seconds);            // and around it: this long
void lan_cars_after();
void lan_cars_say();                            // ours to the others, the computer's racers and the traffic that are ours to drive
void lan_cars_log();                            // HP2_NETDEBUG: where everything is
void lan_car_drives(uint32_t car, bool computer);
