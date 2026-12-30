// Races on one's own network (Multiplayer > LAN): up to 8 players, each in a quick race of their own computer where the others' cars are put where
// those players are (recomp/docs/online.md). What the port's files call from their hooks.
#pragma once
#include <cstdint>
struct Ctx;

bool lan_race();                                // this race is one, from its loading till the menus are back
bool lan_race_runs();                           // and it is not over for us
bool lan_boost(), lan_damage();                 // what its host has given everybody (race_mods.h)
int lan_race_filter();                          // photo.frag's number, 0 none
int lan_photo_effect();                         // the effect of Photo Mode's that it has: ModEffect::photo, 0 none

void lan_menu_register(), lan_menu_open();      // Multiplayer in the main menu
void lan_frame(uint16_t &buttons, uint8_t *pressure);       // the first pad is read: its buttons, active low, are the race's to change
void lan_events(int port, uint32_t queue);      // Joystick::GenerateEventsFromScanners: this port's events are in the queue
void lan_start_race(Ctx &c, void (*orig)(Ctx &));           // FrontendDatabase::StartRace
void lan_pick_track(uint32_t event);            // PickTrackNumberForExpressGame's result
void lan_race_made(uint32_t race);              // the Race is there, or goes on
void lan_step_before(Ctx &c), lan_step_after(Ctx &c);       // World::DoTimestep
bool lan_record_counts();                       // HighScoreTable::MaybeRecordHighScore: false, nothing is put down for this race
bool lan_finish_words(Ctx &c, void (*orig)(Ctx &));         // Player::FillInRaceOverMessages; false: the race is no LAN's, nothing is done
void lan_leaderboard(uint32_t player, bool names);          // Player::RenderHud has written it; names: the drivers' turn
int lan_map_mark(uint32_t car);                 // one of the computer's racers on the minimap: whose mark it is to have (TrackMapMarkerTypes), -1 as the game has it
void lan_arrows(uint32_t player);               // Player::RenderHud has coloured the arrows of who is close behind
bool lan_flow(uint32_t coordinator, uint32_t &to);          // RaceCoordinator::ChangeState; false: it stays as it is
void lan_world_put_back(Ctx &c);                // ReplayManager::RestoreSnapshot has brought a time of the race back that is over
void lan_pause_menu(uint32_t screen);           // PauseMenu::Activate has made it
uint32_t lan_quit_question(int id);             // its Quit Race asks this (a LanguageID): what it asks the host instead, 0 nothing else
