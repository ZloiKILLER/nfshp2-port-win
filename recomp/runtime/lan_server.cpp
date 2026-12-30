#include "lan_server.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <list>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "lan_msg.h"
#include "lan_sock.h"
#include "lan_wire.h"
#include "race_mods.h"

namespace {
const int kStartMs = 10000, kStartReadyMs = 3000;       // Start waits this long; everybody ready: this
const int kGoMs = 1000;                                 // from "everyone is in" to the lights
const int kSilentMs = 12000;                            // a game says something every 5 s (lan_client.cpp's ping)
const int kOthersMs = 120000;                           // a race ends this long after its first finish, whoever has said nothing
const int kKickedMs = 15000;                            // a player who was removed may join again after it (on_remove says 15 s)
const int kHearsMs = 2500;                              // our packets reach a player who said so this lately
const int kTcpMs = 1500;                                // the same of TCP: it is stuck for no longer than this (LAN_BEAT, every 0.7 s)
const int kIdleMs = 10000;                              // with no race and nobody asking: the server ends
const size_t kMostWaiting = 1 << 20, kMostRaces = 4;        // (one that has closed is there until its last words are said)

int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
uint32_t some_number()
{
    static std::random_device r;
    return r();
}
std::string letters(int n)
{
    std::string s;
    while (n-- > 0) s += "0123456789abcdef"[some_number() & 15];
    return s;
}
std::string key_bytes(const uint32_t (&k)[2]) { return std::string((const char *)k, kLanKey); }
// words of a player's for the others' screens: as long as there is room for them, not half a letter, no blanks round them
std::string trimmed(std::string s, size_t most)
{
    s.erase(0, std::min(s.find_first_not_of(' '), s.size()));
    if (s.size() > most) {
        while (most && ((uint8_t)s[most] & 0xC0) == 0x80) most--;
        s.resize(most);
    }
    s.erase(s.find_last_not_of(' ') + 1);
    return s;
}

struct Player;
struct Race;
struct Conn {
    LanSockPtr s;
    std::string in, out;
    std::vector<std::string> cars;              // the messages of its car that came just now
    int64_t heard = 0, close_at = 0;            // close_at: what is on its way first
    int64_t tcp_at = 0;                         // when something last came by it: heard is by UDP too
    bool known = false, over = false;           // known: it has said hello
    Player *player = nullptr;
};
struct Player {
    std::string pid, name, car, place, key;     // place: gives it back after a broken connection; key: of its packets
    Race *race = nullptr;
    Conn *conn = nullptr;
    int64_t gone_at = 0;                        // its connection broke then: its place is kept a while
    int slot = -1;                              // -1: waits for the next race
    bool bot = false;                           // the computer's: it has no game and no connection, and is always ready
    bool ready = true, loaded = false, here = true, away = false, done = false;
    LanOutcome outcome;                         // of the race that is on, as its game says
    bool out = false;                           // of a Knockout
    int rank = 0;                               // in the last race of a series, from 1
    uint32_t ping = 0;
    LanAddr udp;                                // where its packets come from
    int64_t hears_at = -1000000;                // when it last said that ours reach it
};

void flush(Conn &c)
{
    while (!c.out.empty() && !c.over) {
        const int n = c.s->send(c.out.data(), c.out.size());
        if (n < 0) c.over = true;
        if (n <= 0) return;
        c.out.erase(0, (size_t)n);
    }
}
void send(Conn *c, LanFrameKind kind, const void *data, size_t n)
{
    if (!c || c->over) return;
    c->out += lan_frame(kind, data, n);
    if (c->out.size() > kMostWaiting) c->over = true;       // it takes nothing
    flush(*c);
}
template <class T> void tell(Conn *c, const T &m)
{
    const std::string s = lan_word(m);
    send(c, LAN_WORD, s.data(), s.size());
}
void refuse(Conn &c, const std::string &why)
{
    tell(&c, TellNo{why});
    c.close_at = now_ms() + 1000;
}

// One race with its lobby, from its host's coming to the host's leaving
struct Race {
    const LanServerOptions &opt;
    LanSock &udp;
    const std::string id = letters(6);

    std::list<Player> players;                  // the host first, then as they came; the computer's racers after them
    Player *host = nullptr;                     // null: nobody has come yet, or it is closed
    std::string host_name, password;
    LanRules rules;
    LanPhase phase = LAN_OPEN;
    uint32_t race = 0;                          // the number of the last one
    int64_t start_at = 0, launched_at = 0, first_finish = 0;
    size_t began = 0;                           // so many started it
    // a series (lan_kinds.h)
    uint32_t round = 0, rounds = 0;             // its race that is on, or comes; 0: none has begun
    bool held = false;                          // the next one waits for the host's word
    bool by_itself = false;                     // the start that is due is not the host's: the series goes on
    std::map<std::string, uint32_t> points;     // Tournament: by the player's id, so that who comes back has them still
    bool closed = false;                        // everybody has been told: nothing of it is left
    bool changed = false;                       // the lobby is due to everybody
    std::map<std::string, int64_t> removed;     // a player's id: until when

    Race(const LanServerOptions &o, LanSock &u) : opt(o), udp(u) {}

    // ---- what goes out -------------------------------------------------------------------------------------------------------------
    LanSeat seat_of(const Player &p) const
    {
        LanSeat s;
        s.slot = p.slot, s.name = p.name, s.car = p.car, s.ping = p.ping;
        s.ready = p.ready, s.away = p.away, s.loaded = p.loaded, s.done = p.done, s.here = p.here, s.host = &p == host, s.bot = p.bot;
        s.part = p.out || (phase == LAN_RACING && p.outcome.finish == kKnockedOut) || p.outcome.finish == kArrested ? LAN_IS_OUT : LAN_RACES;
        if (const auto has = points.find(p.pid); has != points.end()) s.points = has->second;
        return s;
    }
    void show(const Player *to)                 // the lobby, to one of them; null: to all
    {
        TellRoom m;
        m.id = id, m.host = host_name, m.rules = rules, m.phase = phase, m.race = race, m.round = round, m.rounds = rounds;
        if (start_at) m.start_in = (uint32_t)std::max<int64_t>(1, start_at - now_ms());
        for (const Player *p : by_slot()) m.seats.push_back(seat_of(*p));
        for (const Player &p : players) if (p.slot < 0) m.waiting.push_back({p.name});
        for (const Player &p : players) if (!to || to == &p) m.slot = p.slot, m.hosts = &p == host, tell(p.conn, m);
        if (!to) changed = false;
    }
    // everybody but one, of those in the race
    template <class T> void tell_racers(const T &m, const Player *but = nullptr)
    {
        for (const Player &p : players) if (p.slot >= 0 && &p != but) tell(p.conn, m);
    }

    // ---- who is in it --------------------------------------------------------------------------------------------------------------
    std::vector<Player *> by_slot()
    {
        std::vector<Player *> v;
        for (Player &p : players) if (p.slot >= 0) v.push_back(&p);
        std::sort(v.begin(), v.end(), [](const Player *a, const Player *b) { return a->slot < b->slot; });
        return v;
    }
    // the players, without the computer's racers
    size_t people() const { return (size_t)std::count_if(players.begin(), players.end(), [](const Player &p) { return !p.bot; }); }
    // As many of the computer's as the host wants and there is room for: a player who comes takes the place of one. A series goes on with those it began with
    void fit_bots()
    {
        const size_t most = lan_most_players(rules.kind), room = most - std::min(most, people());
        size_t now = players.size() - people();
        const size_t want = std::min(round ? now : (size_t)rules.bots, room);
        // who is out of the series goes first, then the one behind the others, then the last
        const auto worth = [&](const Player &p) { return std::make_tuple(!p.out, points[p.pid], -p.rank); };
        for (; now > want; now--) {
            auto least = players.end();
            for (auto p = players.begin(); p != players.end(); ++p) if (p->bot && (least == players.end() || worth(*p) <= worth(*least))) least = p;
            players.erase(least);
        }
        for (; now < want; now++) {
            int n = 1;
            const auto named = [&](const Player &p) { return p.name == "CPU " + std::to_string(n); };
            while (std::any_of(players.begin(), players.end(), named)) n++;
            players.emplace_back();
            Player &p = players.back();
            p.bot = true, p.race = this, p.name = "CPU " + std::to_string(n), p.pid = "bot:" + std::to_string(n);
        }
    }
    // an open lobby has no gaps, and nobody waits: the host is the first
    void close_up()
    {
        fit_bots();
        int n = 0;
        for (Player &p : players) p.slot = n++;
        changed = true;
    }
    bool may_start(const Player &p) const { return !p.out && (p.bot || (p.conn && p.here && (&p == host || (p.ready && !p.away)))); }
    // Two players at least, and in a series that has begun one of them and the computer's
    bool can_race() const
    {
        int cars = 0, of_players = 0;
        for (const Player &p : players) if (may_start(p)) cars++, of_players += !p.bot;
        return cars >= 2 && of_players >= (round ? 1 : 2);
    }
    // everybody who races in the next one could now
    bool all_ready() const { return std::all_of(players.begin(), players.end(), [&](const Player &p) { return p.out || may_start(p); }); }
    std::string free_name(const std::string &wanted) const
    {
        const std::string name = wanted.empty() ? "Racer" : wanted;
        for (int n = 1;; n++) {
            const std::string s = n == 1 ? name : name + " " + std::to_string(n);
            if (std::none_of(players.begin(), players.end(), [&](const Player &p) { return p.name == s; })) return s;
        }
    }
    void seat(Player &p, Conn &c, bool returned)
    {
        TellIn m;
        m.name = p.name, m.place = p.place = letters(24), m.hold_ms = (uint32_t)opt.hold_ms, m.returned = returned;
        for (uint32_t &k : m.key) k = some_number();
        p.key = key_bytes(m.key);
        p.conn = &c, c.player = &p;
        tell(&c, m);
        show(&p);
    }
    Player &take_in(Conn &c, const SayHello &m)
    {
        Player &p = *players.emplace(std::find_if(players.begin(), players.end(), [](const Player &x) { return x.bot; }));
        p.pid = m.pid, p.name = free_name(trimmed(m.name, 15)), p.car = trimmed(m.car, 23), p.race = this;
        p.out = round && rules.kind == LAN_KNOCKOUT;            // (it goes on among those who began it)
        if (!host) host = &p, host_name = p.name, password = m.password, set_rules(m.rules);
        only_its_cars();
        if (phase == LAN_OPEN) close_up();
        seat(p, c, false);
        changed = true;
        return p;
    }

    // ---- what a player says --------------------------------------------------------------------------------------------------------
    void set_rules(const LanRules &r)           // what of it there is and makes sense
    {
        changed = true;
        if (round) { rules.edit = r.edit; return; }             // (a series is raced by the rules it began with)
        const uint32_t kind = r.kind < LAN_KINDS && people() <= lan_most_players(r.kind) ? r.kind : (uint32_t)LAN_SINGLE;
        if (kind != rules.kind) points.clear();
        rules = r, rules.kind = kind;
        rules.session = trimmed(r.session, 24), rules.track = trimmed(r.track, 47), rules.car_for_all = trimmed(r.car_for_all, 7);
        rules.cops = std::clamp(r.cops, 1u, kLanMostCops), rules.cop = trimmed(r.cop, 23), rules.cop2 = trimmed(r.cop2, 23);
        if (rules.cop2 == rules.cop) rules.cop2.clear();
        rules.bots = std::min(r.bots, lan_most_bots(kind)), rules.bot_skill = std::min(r.bot_skill, 2u);
        if (rules.session.empty()) rules.session = trimmed(host_name + "'s race", 24);
        rules.tn = std::min(r.tn, 99u), rules.laps = std::clamp(r.laps, 1u, 99u), rules.cls = std::min(r.cls, 9u);
        rules.most = std::max(std::clamp<uint32_t>(r.most, 2, lan_most_players(kind)), (uint32_t)people());
        rules.races = std::clamp(r.races, kLanFewestRaces, kLanMostRaces);
        if (!lan_series(kind)) rules.stops.clear();
        if (rules.stops.size() > kLanMostRaces) rules.stops.resize(kLanMostRaces);
        for (LanStop &s : rules.stops) s.track = trimmed(s.track, 47), s.tn = std::min(s.tn, 99u);
        rules.mods = lan_mods(r.mods), rules.filter = (uint32_t)lan_filter((int)std::min(r.filter, 99u));
        only_its_cars();
        if (phase == LAN_OPEN) close_up();
    }
    // the extra cars are for a race that has them: chosen in another one, or while this one had them, they are nobody's (Random)
    void only_its_cars()
    {
        if (rules.mods & OPT_CARS) return;
        if (extra_car(rules.car_for_all)) rules.car_for_all.clear();
        for (Player &p : players) if (extra_car(p.car)) p.car.clear();
    }
    void open(Conn &c, const SayHello &m)
    {
        take_in(c, m);
        fprintf(stderr, "lan: hosting on port %u: %s (%s), %s, track %u, race id %s\n", opt.port, rules.session.c_str(), host_name.c_str(), lan_kind_name(rules.kind), rules.tn, id.c_str());
    }
    void enter(Conn &c, const SayHello &m)
    {
        const auto r = removed.find(m.pid);
        if (r != removed.end() && r->second > now_ms()) return refuse(c, "You were removed from this session: wait a little.");
        if (!password.empty() && m.password != password) return refuse(c, m.password.empty() ? "This session has a password." : "That is not this session's password.");
        if (people() >= rules.most) return refuse(c, "This session is full.");
        const Player &p = take_in(c, m);
        fprintf(stderr, "lan: %s joined%s\n", p.name.c_str(), phase == LAN_OPEN ? "" : " (waits for the next race)");
    }
    void on_seat(Player &p, const SaySeat &m)
    {
        if (phase != LAN_OPEN && p.slot >= 0) return;
        p.ready = m.ready, p.away = m.away, p.here = m.here, p.car = trimmed(m.car, 23);
        only_its_cars();
        changed = true;
    }
    void on_remove(const SayRemove &m)
    {
        for (Player &p : players) {
            if (&p == host || p.bot || p.slot != m.slot || p.name != m.name) continue;
            removed[p.pid] = now_ms() + kKickedMs;
            fprintf(stderr, "lan: %s is removed by the host\n", p.name.c_str());
            say_out(p, host_name + " removed you from the session. You can join again in 15 s.");
            return out(p);
        }
    }
    void say_out(Player &p, const std::string &words)
    {
        if (!p.conn) return;
        tell(p.conn, TellOut{words});
        p.conn->close_at = now_ms() + 1000;
        p.conn->player = nullptr, p.conn = nullptr;
    }
    void on_done(Player &p, const SayDone &m)
    {
        if (phase != LAN_RACING || p.slot < 0 || p.done) return;
        p.done = changed = true;
        p.outcome = {m.finish, m.progress, m.quit};
        const std::vector<Player *> in = by_slot();
        const int64_t to_go = std::count_if(in.begin(), in.end(), [](const Player *x) { return !x->bot && !x->done; });
        if (m.quit && &p == host && to_go) return call_off();
        if (!first_finish && (lan_home(m.finish) || to_go <= 1)) first_finish = now_ms();
        if (m.quit) tell_racers(TellGone{p.slot, p.name, "quit the race"}, &p);
        all_done();
    }
    // one of the computer's racers, from the game that drives it: the first word of it counts
    void on_bot_done(const SayBotDone &m)
    {
        if (phase != LAN_RACING) return;
        for (Player &p : players) if (p.bot && p.slot >= 0 && p.slot == m.slot && !p.done) p.done = changed = true, p.outcome = {m.finish, m.progress, false};
    }
    void on_word(Player &p, const std::string &data)
    {
        SaySeat seat;
        SayRules set;
        SayRemove remove;
        SayDone done;
        SayBotDone bot_done;
        SayPing ping;
        SayStart start;
        SayEnough enough;
        SayLoaded loaded;
        SayLeave leave;
        if (lan_is(data, ping)) {
            tell(p.conn, TellPong{ping.n});
            const uint32_t ms = std::min(ping.last, 9999u);
            if (ms && (ms > p.ping + 3 || ms + 3 < p.ping)) p.ping = ms, changed = true;
        } else if (lan_is(data, seat)) on_seat(p, seat);
        else if (lan_is(data, loaded)) {
            if (phase == LAN_LOADING && p.slot >= 0) p.loaded = changed = true, all_loaded();
        } else if (lan_is(data, bot_done)) {
            if (p.slot >= 0) on_bot_done(bot_done);
        } else if (lan_is(data, done)) on_done(p, done);
        else if (lan_is(data, leave)) {
            p.conn->close_at = now_ms() + 1000;
            p.conn->player = nullptr, p.conn = nullptr;
            out(p);
        } else if (&p != host) return;
        else if (lan_is(data, set)) {
            if (phase == LAN_OPEN) set_rules(set.rules);
        } else if (lan_is(data, start)) on_start();
        else if (lan_is(data, enough)) on_enough();
        else if (lan_is(data, remove)) on_remove(remove);
    }

    // ---- the race ------------------------------------------------------------------------------------------------------------------
    // Its host has quit while others still race: it is over for them too. In a series it does not count, and waits for the host's word to be raced again
    void call_off()
    {
        const std::string words = "quit: the race is over";
        fprintf(stderr, "lan: race %u: %s %s\n", race, host_name.c_str(), words.c_str());
        tell_racers(TellStop{words, host_name}, host);
        for (const Player &p : players) if (p.slot < 0) tell(p.conn, TellNote{words, host_name});
        held = round > 0;
        race_over(false);
    }
    void on_start()
    {
        if (phase != LAN_OPEN) return;
        if (start_at) start_at = 0, held = true;
        else if (people() > 1 || round) held = by_itself = false, start_at = now_ms() + kStartMs, hurry();
        changed = true;
    }
    // everybody is ready: no need to wait the ten seconds
    void hurry()
    {
        if (!start_at || by_itself || !all_ready()) return;
        const int64_t soon = now_ms() + kStartReadyMs;
        if (soon < start_at) start_at = soon, changed = true;
    }
    void launch()
    {
        start_at = 0;
        std::vector<Player *> in;                               // as they stand on the grid
        for (Player &p : players) if (may_start(p)) in.push_back(&p);
        std::stable_partition(in.begin(), in.end(), [](const Player *p) { return p->bot; });
        if (!can_race() || !host || !(host->out || may_start(*host))) {
            if (host) tell(host->conn, TellNote{"Nobody else is ready.", ""});
            held = changed = true;
            return;
        }
        TellRace m;
        m.race = ++race, m.seed = some_number(), m.rules = rules;
        const bool series = lan_series(rules.kind);
        std::vector<const Player *> late;                       // who is out of the series now, not ready for its race
        if (series) {
            if (!round) {
                round = 1, rounds = lan_rounds(rules.kind, rules.races, (uint32_t)in.size());
                points.clear();
                for (Player &p : players) p.out = false, p.rank = 0;
            }
            if (rules.kind == LAN_KNOCKOUT)
                for (Player &p : players) if (!p.out && !may_start(p)) late.push_back(&p), p.out = true;
            std::stable_sort(in.begin(), in.end(), [this](const Player *a, const Player *b) {
                const uint32_t of_a = points[a->pid], of_b = points[b->pid];
                return of_a != of_b ? of_a > of_b : a->rank < b->rank;
            });
            if (!rules.stops.empty()) {
                const LanStop &s = rules.stops[(round - 1) % rules.stops.size()];
                m.rules.track = s.track, m.rules.tn = s.tn, m.rules.rev = s.rev, m.rules.there = s.there;
                m.rules.stops.clear();
            }
        }
        m.round = round, m.rounds = rounds;
        m.rules.laps = lan_laps(rules.kind, rules.laps, (uint32_t)in.size(), m.rules.there);
        if (rules.kind == LAN_COP) {
            const auto the_players = [&] { return std::find_if(in.begin(), in.end(), [](const Player *p) { return !p->bot; }); };         // (the computer's are no police)
            const uint32_t cops = std::min(lan_cops(rules.cops, (uint32_t)in.size()), (uint32_t)(in.end() - the_players()));
            std::vector<Player *> police;
            const auto take = [&](std::vector<Player *>::iterator who) { police.push_back(*who), in.erase(who); };
            for (uint32_t i = 0; i < cops; i++) {
                const auto named = std::find_if(the_players(), in.end(), [&](const Player *p) { return p->name == (i ? rules.cop2 : rules.cop); });
                if (named != in.end()) take(named);
            }
            for (uint32_t any = m.seed; police.size() < cops; any /= kLanSeats) take(the_players() + any % (in.end() - the_players()));
            for (Player *p : police) m.police |= 1u << in.size(), in.push_back(p);         // they start elsewhere: the last places are theirs
        }
        phase = LAN_LOADING, launched_at = now_ms(), first_finish = 0, began = in.size();
        for (Player &p : players) p.loaded = p.bot, p.done = false, p.outcome = LanOutcome(), p.slot = -1;
        for (Player *p : in) p->slot = (int)m.seats.size(), p->here = p->bot, m.seats.push_back(seat_of(*p));
        show(nullptr);
        for (const Player &p : players) {
            if (p.slot >= 0) m.slot = p.slot, tell(p.conn, m);
            else if (std::find(late.begin(), late.end(), &p) != late.end()) tell(p.conn, TellNote{"You were not ready: you are out of the Knockout.", ""});
            else if (!p.out) tell(p.conn, TellNote{"You were not ready: the race started without you.", ""});
        }
        fprintf(stderr, "lan: race %u starts: %s, %zu cars, %zd of them the computer's, track %u, %u laps%s\n", race, lan_kind_name(rules.kind), in.size(),
                (size_t)std::count_if(in.begin(), in.end(), [](const Player *p) { return p->bot; }), m.rules.tn, m.rules.laps,
                series ? (", " + std::to_string(round) + " of " + std::to_string(rounds)).c_str() : "");
    }

    // ---- a series -------------------------------------------------------------------------------------------------------------------
    void tell_all(const std::string &words, const std::string &who = "")
    {
        for (const Player &p : players) tell(p.conn, TellNote{words, who});
        fprintf(stderr, "lan: %s\n", (who.empty() ? words : who + " " + words).c_str());
    }
    void series_ends()
    {
        round = rounds = 0, start_at = 0, held = false, changed = true;
        for (Player &p : players) p.out = false, p.rank = 0;
        if (phase == LAN_OPEN) close_up();
    }
    void on_enough()
    {
        if (!round || phase != LAN_OPEN) return;
        tell_all(std::string("The host ended the ") + lan_kind_name(rules.kind) + ".");
        series_ends();
    }
    // its race is over: who is where, and who is out
    void count_the_race()
    {
        std::vector<Player *> in = by_slot();
        std::stable_sort(in.begin(), in.end(), [](const Player *a, const Player *b) { return lan_order(a->outcome) < lan_order(b->outcome); });
        for (size_t i = 0; i < in.size(); i++) in[i]->rank = (int)i + 1;
        if (rules.kind == LAN_TOURNAMENT) {
            for (const Player *p : in) if (!p->outcome.left) points[p->pid] += lan_points((uint32_t)p->rank);
        } else {
            // the last one is out; who left it is the last, and then nobody else is
            const bool left = in.size() < began || std::any_of(in.begin(), in.end(), [](const Player *p) { return p->outcome.left; });
            for (Player &p : players) p.out = p.out || p.slot < 0 || p.outcome.left;
            if (!left && in.size() > 1) {
                in.back()->out = true;
                if (in.size() > 2) tell_all("is knocked out", in.back()->name);
            }
        }
        round++;
    }
    // is it decided?
    void series_goes_on()
    {
        if (!round) return;
        if (rules.kind == LAN_KNOCKOUT) {
            // (with no player in it any more nobody races on: the computer's best one has won)
            const Player *best = nullptr;
            int still_in = 0, of_players = 0;
            for (const Player &p : players) {
                if (p.out) continue;
                if (!best || p.rank < best->rank) best = &p;
                still_in++, of_players += !p.bot;
            }
            if (still_in > 1 && of_players) return;
            if (best) tell_all("wins the Knockout!", best->name);
        } else {
            if (round <= rounds) return;
            const Player *best = nullptr;
            for (const Player &p : players)
                if (!best || points[p.pid] > points[best->pid] || (points[p.pid] == points[best->pid] && p.rank && p.rank < best->rank)) best = &p;
            if (best) tell_all("wins the Tournament: " + std::to_string(points[best->pid]) + " points", best->name);
        }
        series_ends();
    }
    // the next one starts by itself once everybody is back, unless the host has stopped that
    void series_tick(int64_t t)
    {
        const bool can = round && !held && can_race() && all_ready();
        if (can && !start_at) start_at = t + kStartMs, by_itself = changed = true;
        else if (start_at && by_itself && !can) start_at = 0, changed = true;
    }
    void all_loaded()
    {
        if (phase != LAN_LOADING) return;
        const std::vector<Player *> in = by_slot();
        if (in.size() < 2 || std::all_of(in.begin(), in.end(), [](const Player *p) { return p->bot; })) {
            tell_racers(TellStop{"Too few players loaded: the race is called off.", ""});
            fprintf(stderr, "lan: race %u is called off\n", race);
            return race_over(false);
        }
        if (!std::all_of(in.begin(), in.end(), [](const Player *p) { return p->loaded; })) return;
        phase = LAN_RACING;
        show(nullptr);
        tell_racers(TellLights{(uint32_t)kGoMs});
        fprintf(stderr, "lan: race %u: everybody is in after %.1f s\n", race, (double)(now_ms() - launched_at) / 1000);
    }
    void too_slow()
    {
        for (Player *p : by_slot()) {
            if (p->loaded) continue;
            tell(p->conn, TellStop{"Your game did not load in time: you race in the next one.", ""});
            tell_racers(TellGone{p->slot, p->name, "did not load in time"}, p);
            fprintf(stderr, "lan: %s did not load in time\n", p->name.c_str());
            p->slot = -1;
        }
        changed = true;
        all_loaded();
    }
    void all_done()
    {
        if (phase != LAN_RACING) return;
        const std::vector<Player *> in = by_slot();
        if (std::all_of(in.begin(), in.end(), [](const Player *p) { return p->bot || p->done; })) race_over(true);
    }
    // the lobby is open again, with who waited for it. counts: it was raced to its end
    void race_over(bool counts)
    {
        if (round && counts) count_the_race();
        phase = LAN_OPEN, start_at = first_finish = 0;
        for (Player &p : players) p.loaded = p.done = false, p.outcome = LanOutcome();
        close_up();
        series_goes_on();
    }

    // ---- who goes ------------------------------------------------------------------------------------------------------------------
    void out(Player &p)
    {
        const bool was_host = &p == host;
        if (phase != LAN_OPEN && p.slot >= 0 && !p.outcome.left && !was_host) tell_racers(TellGone{p.slot, p.name, "left the race"}, &p);
        fprintf(stderr, "lan: %s is out%s\n", p.name.c_str(), was_host ? ", the host" : "");
        if (p.conn) p.conn->player = nullptr;
        players.remove_if([&](const Player &x) { return &x == &p; });
        changed = true;
        if (was_host) return shut();            // (a race that is on too)
        if (phase == LAN_OPEN) {
            close_up();
            if (people() < 2 && !round) start_at = 0;
            series_goes_on();
        }
        all_loaded();
        all_done();
    }
    void shut()
    {
        if (closed) return;
        closed = true;
        for (Player &p : players) say_out(p, host_name + " closed this session.");
        players.clear();
        host = nullptr;
        fprintf(stderr, "lan: the session is closed\n");
    }

    // ---- the cars -----------------------------------------------------------------------------------------------------------------
    // a message of a player's game to the others': the cars' places by UDP where it gets through, the rest by TCP
    void pass_on(const Player &from, const char *data, size_t n)
    {
        if (phase == LAN_OPEN || from.slot < 0 || n < 2 || n > kLanState) return;
        const int64_t t = now_ms();
        const std::string mine = (char)from.slot + std::string(data, n);
        for (const Player &p : players) {
            if (&p == &from || p.slot < 0 || !p.conn) continue;
            if (!lan_is_place((const uint8_t *)data, n)) send(p.conn, LAN_CAR, mine.data(), mine.size());
            else if (t - p.hears_at < kHearsMs) udp.send_to(p.udp, (lan_packet(LAN_PLACE_OF, p.key) + mine).data(), 5 + kLanKey + mine.size());
            // (only while TCP moves: what waits in it for a connection that is cut comes seconds later, places long left)
            else if (t - p.conn->tcp_at < kTcpMs && p.conn->out.empty()) send(p.conn, LAN_CAR, mine.data(), mine.size());
        }
    }
    // the race for the lists of those who look for one
    std::string card() const
    {
        LanCard c;
        c.id = id, c.fit = opt.fit, c.session = rules.session, c.host = host_name, c.track = rules.track, c.kind = rules.kind, c.laps = rules.laps, c.rev = rules.rev;
        c.races = rounds ? rounds : lan_rounds(rules.kind, rules.races, (uint32_t)players.size());
        c.players = (uint32_t)people(), c.bots = (uint32_t)(players.size() - people()), c.most = rules.most, c.phase = phase, c.locked = !password.empty();
        return lan_pack(c);
    }

    // whoever looks for a race may have this one
    bool shown() const { return host && !closed; }
    void tick(int64_t t)
    {
        for (bool again = true; again;) {
            again = false;
            for (Player &p : players)
                if (!p.bot && !p.conn && t - p.gone_at > opt.hold_ms) { out(p); again = true; break; }
        }
        if (phase == LAN_LOADING && t - launched_at > opt.load_ms) too_slow();
        if (phase == LAN_RACING && first_finish && t - first_finish > kOthersMs) race_over(true);
        if (phase == LAN_OPEN) series_tick(t);
        if (phase == LAN_OPEN && start_at) {
            hurry();
            if (t >= start_at) launch();
        }
        if (changed) show(nullptr);
    }
};
}   // namespace

struct LanServer::Impl {
    const LanServerOptions opt;
    LanSockPtr listener, udp;
    std::thread thread;
    std::atomic<bool> stop{false};
    std::mutex m;                               // of the two below
    int64_t until = now_ms() + kIdleMs;         // it stays till then with no race: one is about to be made
    bool ending = false;

    std::list<Conn> conns;
    std::list<Race> races;

    explicit Impl(const LanServerOptions &o) : opt(o) {}

    Race *race_of(const std::string &id)
    {
        for (Race &r : races) if (r.id == id && r.shown()) return &r;
        return nullptr;
    }

    // ---- what comes in -------------------------------------------------------------------------------------------------------------
    void on_hello(Conn &c, const SayHello &m)
    {
        c.known = true;
        if (const std::string unfit = lan_unfit(opt.fit, m.fit); !unfit.empty()) return refuse(c, lan_unfit_words(unfit));
        if (m.aim == LAN_TO_OPEN) {
            if (m.ticket != opt.owner) return refuse(c, "Only this computer's own game opens races here.");
            if (races.size() >= kMostRaces) return refuse(c, "Your last session is not closed yet: try again.");
            races.emplace_back(opt, *udp);
            races.back().open(c, m);
        } else if (m.aim == LAN_TO_ENTER) {
            if (Race *r = race_of(m.ticket)) r->enter(c, m);
            else refuse(c, "This session is closed.");
        } else {
            for (Race &r : races)
                for (Player &p : r.players) {
                    if (m.ticket.empty() || p.place != m.ticket) continue;
                    if (p.conn) p.conn->player = nullptr, p.conn->over = true;          // its old connection, not noticed yet
                    p.gone_at = 0, p.hears_at = -1000000;
                    r.seat(p, c, true);
                    r.changed = true;
                    return;
                }
            refuse(c, "Your place in the session is given up.");
        }
    }
    void hand_over(Conn &c)
    {
        lan_newest_places(c.cars, 0);
        for (const std::string &m : c.cars) if (c.player) c.player->race->pass_on(*c.player, m.data(), m.size());
        c.cars.clear();
    }
    void on_frame(Conn &c, uint8_t kind, const std::string &data)
    {
        if (kind == LAN_WORD) {
            hand_over(c);
            SayHello hello;
            if (c.player) c.player->race->on_word(*c.player, data);
            else if (!c.known && lan_is(data, hello)) on_hello(c, hello);
        }
        else if (kind == LAN_CAR) c.cars.push_back(data);
        else if (kind == LAN_BEAT) send(&c, LAN_BEAT, nullptr, 0);
        else if (kind == LAN_WHO) {
            for (const Race &r : races) if (r.shown()) { const std::string s = r.card(); send(&c, LAN_RACE, s.data(), s.size()); }
            send(&c, LAN_RACE, nullptr, 0);
        }
    }
    void on_packet(const LanAddr &from, const uint8_t *p, size_t n)
    {
        if (!lan_is_packet(p, n)) return;
        if (p[4] == LAN_ASK) {
            for (const Race &r : races) {
                const std::string here = r.shown() ? lan_packet(LAN_HERE, r.card()) : "";
                if (!here.empty() && here.size() <= kLanPacket) udp->send_to(from, here.data(), here.size());
            }
            return;
        }
        if ((p[4] != LAN_KNOCK && p[4] != LAN_PLACE) || n < 5 + kLanKey + 1) return;
        for (Race &r : races)
            for (Player &q : r.players) {
                if (q.key.size() != kLanKey || memcmp(q.key.data(), p + 5, kLanKey)) continue;
                q.udp = from;
                if (p[5 + kLanKey]) q.hears_at = now_ms();
                if (q.conn) q.conn->heard = now_ms();
                if (p[4] == LAN_KNOCK) {
                    const std::string yes = lan_packet(LAN_KNOCKED, q.key);
                    udp->send_to(from, yes.data(), yes.size());
                } else r.pass_on(q, (const char *)p + 5 + kLanKey + 1, n - (5 + kLanKey + 1));
                return;
            }
    }

    // ---- the thread --------------------------------------------------------------------------------------------------------------
    void read(Conn &c)
    {
        char part[16384];
        for (int n; !c.over && (n = c.s->receive(part, sizeof part)) != 0;) {
            if (n < 0) { c.over = true; break; }
            c.in.append(part, (size_t)n);
            c.heard = c.tcp_at = now_ms();
            uint8_t kind;
            std::string data;
            int got;
            while (!c.close_at && (got = lan_next_frame(c.in, kind, data)) != 0) {
                if (got < 0) { c.over = true; break; }
                on_frame(c, kind, data);
            }
            if (c.close_at) c.in.clear();
        }
        hand_over(c);
    }
    void tick(int64_t t)
    {
        for (Conn &c : conns) {
            flush(c);
            if (t - c.heard > (c.known ? kSilentMs : 5000)) c.over = true;
            if (c.close_at && (t >= c.close_at)) c.over = true;
        }
        for (Conn &c : conns)
            if (c.over && c.player) {
                fprintf(stderr, "lan: the connection of %s broke: its place is kept %d s\n", c.player->name.c_str(), opt.hold_ms / 1000);
                c.player->conn = nullptr, c.player->gone_at = t, c.player = nullptr;
            }
        conns.remove_if([](const Conn &c) { return c.over; });
        for (Race &r : races) r.tick(t);
        races.remove_if([](const Race &r) { return r.closed; });
    }
    // no race, and none is about to be made
    bool idle(int64_t t)
    {
        std::lock_guard<std::mutex> l(m);
        if (!races.empty()) until = t + 1500;               // (the last words of a race that has closed go first)
        return ending = t >= until;
    }
    void run()
    {
        while (!stop) {
            std::vector<LanWait> on = {{listener.get()}, {udp.get()}};
            for (const Conn &c : conns) on.push_back({c.s.get(), !c.out.empty()});
            lan_wait(on, 50);
            LanAddr from;
            while (LanSockPtr s = lan_accept(*listener, from)) {
                if (conns.size() >= 32) continue;
                conns.emplace_back();
                conns.back().s = s, conns.back().heard = conns.back().tcp_at = now_ms();
            }
            uint8_t packet[2048];
            for (int n, k = 0; k < 512 && (n = udp->receive_from(from, packet, sizeof packet)) > 0; k++) on_packet(from, packet, (size_t)n);
            for (Conn &c : conns) read(c);
            const int64_t t = now_ms();
            tick(t);
            if (idle(t)) break;
        }
        races.clear(), conns.clear();
        listener.reset(), udp.reset();
    }
};

LanServer::LanServer(std::unique_ptr<Impl> impl) : d(std::move(impl)) {}
std::unique_ptr<LanServer> LanServer::open(const LanServerOptions &options)
{
    auto d = std::make_unique<Impl>(options);
    d->listener = lan_listen(options.port, options.here);
    d->udp = lan_udp(options.port, options.here);
    if (!d->listener || !d->udp) return nullptr;
    Impl *run = d.get();
    d->thread = std::thread([run] { run->run(); });
    return std::unique_ptr<LanServer>(new LanServer(std::move(d)));
}
LanServer::~LanServer()
{
    d->stop = true;
    if (d->thread.joinable()) d->thread.join();
}
bool LanServer::stay()
{
    std::lock_guard<std::mutex> l(d->m);
    if (d->ending) return false;
    d->until = now_ms() + kIdleMs;
    return true;
}
