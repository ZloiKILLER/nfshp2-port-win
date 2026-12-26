// What a LAN race can be of: the tracks, the cars with their classes and paints, and which car a player is given (lan_choice.cpp). For the pages that
// choose (lan_menu.cpp) and the race that loads them (lan_race.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "lan_msg.h"

// ---- tracks
bool lan_track(int n);                          // there is one of this number
std::string lan_track_name(int n);              // "Coastal Parklands"
bool lan_track_there(int n);                    // from one place to another, not round
int lan_track_beside(int n, int way, bool round = false);       // the next one, or the one before; round: of those that go round
void lan_plan(LanRules &rules, uint32_t seed);  // a series' tracks, by its settings; those it has already stay while they fit

// ---- cars
// a player's choice, as the lobby's messages have it: "t5s1", the car's type and which of its paints, from 0. -1, or no word at all: the race's
// number picks
struct LanCar {
    int type = -1, paint = -1;
};
LanCar lan_car_of(const std::string &word);
LanCar lan_police_of(const std::string &word);              // and what they drive as the police (Be the Cop): "t5s1/t41"
std::string lan_word_of(const LanCar &car, const LanCar &police = {});

// Classes: 1 to 5 are the game's own (its car selection prints them), 0 any race car, then the NFS editions and the police by themselves
enum : int { LAN_ANY_CLASS = 0, LAN_NFS = 7, LAN_POLICE = 8 };
const char *lan_class_name(int cls);
bool lan_class(int cls);                        // there is one of this number
int lan_class_beside(int cls, int way);
bool lan_in_class(int type, int cls);

// extras: with Extras > Extra Cars & Liveries, when the race's host has them
std::vector<int> lan_cars(int cls, bool extras);            // that can be chosen
std::string lan_car_name(int type);             // "Chevrolet Corvette Z06"
std::string lan_car_model(int type);            // "Corvette Z06"
std::vector<std::string> lan_paints(int type, bool extras); // their names

// the car a racer gets
struct LanRide {
    uint32_t type = 0, skin = 0;                // the game's numbers
    bool chosen = false;
};
LanRide lan_ride(const LanRules &rules, uint32_t seed, int slot, const std::string &word, bool police = false);
// and the k-th car of the traffic, in place of the one the game took
LanRide lan_traffic_ride(uint32_t seed, int k, uint32_t was);

// what two games must have alike to race: the messages, the cars, the tracks (lan_wire.h: lan_unfit)
std::string lan_fit();
