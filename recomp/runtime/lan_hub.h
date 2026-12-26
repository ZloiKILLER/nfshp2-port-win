// The port's side of the LAN: the one client of this game (lan_client.h), started with hp2.ini's words, and what it and the race have to say shown on
// the picture. For lan_menu.cpp and the race's files.
#pragma once
#include <string>

#include "lan_client.h"

bool lan_open();                                // the pages are used: look for races from now on, until they are left (lan_frame sees to that)
LanClient *lan_client();                        // nullptr: not open
const LanView &lan_view();                      // what is known; empty when not open
unsigned lan_view_no();                         // another number with each new one
void lan_look();                                // take the newest now: after a wish of the player's, which the client answers at once
void lan_names();                               // our name or hp2.ini's lan_address may be another one now
std::string lan_alert();                        // the host's last word to who is out of its session, for a window; once

std::string lan_my_name();                      // the profile's
std::string lan_my_addresses();                 // for the others to type: "192.168.0.5, 26.1.2.3"; "": on no network
bool lan_page(const std::string &screen);       // is it one of the LAN's

// The LAN's pages are left, so that its client may go: not in a lobby, not in a race of its, lost or not, to its very end, and not before the menus
// are up again after that (screen: the game's, "" while none is)
struct LanPagesLeft {
    int64_t there = 0;
    bool now(int64_t t, bool in_lobby, LanGame state, const std::string &screen)
    {
        if (in_lobby || state != LAN_AT_MENUS || screen.empty() || lan_page(screen)) there = t;
        return t - there >= 3000;
    }
};
inline bool lan_page(const std::string &screen) { return !screen.compare(0, 6, "PC LAN"); }
