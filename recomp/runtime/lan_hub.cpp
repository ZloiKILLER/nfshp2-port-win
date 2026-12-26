#include "lan_hub.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

#include "lan_choice.h"
#include "lan_race.h"
#include "lan_sock.h"
#include "lan_words.h"
#include "pcconfig.h"
#include "pcmenu.h"
#include "race_notices.h"

namespace {
LanClient *g_client;                            // once made it stays: a session of ours that we have left has yet to say so to the others, and the exe's
bool g_open;                                    // own end closes the connections, which they see
LanView g_view;
unsigned g_view_no;
RaceNotices g_news;                             // the race's own
PageNotices g_page_news;
std::string g_alert;

// a word of hp2.ini as it should be: so many of these letters
bool is_word(const char *s, size_t least, size_t most, const char *letters)
{
    const size_t n = strlen(s);
    return n >= least && n <= most && (!letters || strspn(s, letters) == n);
}
// Who has no name is "Racer" and four digits, the same ones each time; the id tells two such with the same digits apart, and who comes back
void first_words()
{
    std::random_device any;
    bool made = false;
    const auto make = [&](char *to, size_t room, const char *format, unsigned value) { snprintf(to, room, format, value), made = true; };
    if (!is_word(g_cfg.online_guest, 4, 4, "0123456789")) make(g_cfg.online_guest, sizeof g_cfg.online_guest, "%04u", any() % 10000);
    if (!is_word(g_cfg.online_password, 1, 16, nullptr)) make(g_cfg.online_password, sizeof g_cfg.online_password, "%06u", any() % 1000000);
    if (!is_word(g_cfg.online_pid, 16, 16, "0123456789abcdef"))
        for (int half = 0; half < 2; half++) make(g_cfg.online_pid + 8 * half, 9, "%08x", any());
    if (made) pc_config_save();
}
void close()
{
    g_client->close();
    g_open = false;
    g_view = LanView(), g_view_no++;
    g_page_news = PageNotices(), g_alert.clear();
}

// What the client has to say goes where it belongs: over the race, on the pages (after the race that is on, or never, if that race says it itself), or
// into a window (lan_menu.cpp)
void take_notes()
{
    for (LanNote n; g_client->next(n);) {
        if (n.what == LanNote::ALERT) g_alert = n.text;
        else if (n.what == LanNote::RACE) lan_news(n.text);
        else if (n.what == LanNote::LATER || (n.what == LanNote::PAGES && !lan_race())) g_page_news.say(n.text);
    }
}
// The race's words and the connection's, by the game's own interface: the line that stays, and the news under it
void show_words(const std::string &screen)
{
    const PcNoticePlace place = pc_loading_screen() ? NOTICES_LOADING : lan_race() || pc_racing() ? NOTICES_IN_RACE : NOTICES_ON_PAGES;
    const bool page_up = place == NOTICES_ON_PAGES && lan_page(screen);
    std::string line;
    std::vector<std::string> news;
    if (place != NOTICES_ON_PAGES || page_up) line = lan_line(g_view, lan_now());
    if (place == NOTICES_IN_RACE) {
        for (const std::string &own : {lan_going_back(), lan_time_left()}) if (line.empty()) line = own;
        g_news.at(lan_now());
        for (const auto &n : g_news.news) news.push_back(n.first);
    }
    if (const std::string &now = g_page_news.at(lan_now(), page_up); !now.empty()) news.push_back(now);
    pc_notices(line, news, place);
}
}   // namespace

bool lan_open()
{
    first_words();
    if (!g_client) {
        LanSetup s;
        s.port = (uint16_t)g_cfg.lan_port, s.fit = lan_fit(), s.pid = g_cfg.online_pid;
        g_client = new LanClient(s);
        fprintf(stderr, "lan: port %d, to race with: %s, this computer: %s\n", g_cfg.lan_port, s.fit.c_str(), lan_my_addresses().c_str());
    }
    lan_names();
    g_client->open();
    g_open = true;
    lan_look();
    return true;
}
LanClient *lan_client() { return g_open ? g_client : nullptr; }
const LanView &lan_view() { return g_view; }
unsigned lan_view_no() { return g_view_no; }
void lan_look() { if (g_open && g_client->look(g_view)) g_view_no++; }
void lan_names() { g_client->name(lan_my_name()), g_client->address(g_cfg.lan_address); }

std::string lan_my_name()
{
    const std::string own = pc_profile_name();
    return own.empty() ? std::string("Racer") + g_cfg.online_guest : own;
}
std::string lan_alert() { std::string text; text.swap(g_alert); return text; }
std::string lan_my_addresses()
{
    std::string all;
    for (const LanNetwork &network : lan_networks()) {
        LanAddr mine;
        mine.ip = network.ip;
        if (!all.empty()) all += ", ";
        all += mine.text();
    }
    return all;
}

void lan_say(const void *message, size_t n) { if (g_open) g_client->send(message, n); }
void lan_news(const std::string &text)
{
    fprintf(stderr, "lan: said: %s\n", notice_plain(text).c_str());
    g_news.say(text, lan_now());
}

void lan_frame(uint16_t &buttons, uint8_t *pressure)
{
    const std::string screen = pc_screen();
    static LanPagesLeft left;
    if (left.now(lan_now(), !g_open || g_view.room.in, g_lan.state, screen)) close(), pc_notices("", {}, NOTICES_ON_PAGES);
    if (g_open) {
        // the player is there while a button is pressed, or the pointer moves the highlight
        static int row_was;
        const int row = screen == "New Main Menu" ? pc_main_menu_row() : screen.empty() ? -1 : pc_page_row(screen.c_str());
        if (buttons != 0xFFFF || row != row_was) g_client->touched();
        row_was = row;
        g_client->at(g_lan.state, g_lan.state == LAN_AT_MENUS && lan_page(screen));
        lan_look();
        take_notes();
    }
    lan_race_frame(screen);
    if (!lan_race()) g_news = RaceNotices();
    if (g_open) show_words(screen);
    lan_race_pad(screen, buttons, pressure);
}
