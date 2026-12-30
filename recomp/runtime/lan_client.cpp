#include "lan_client.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <mutex>
#include <random>
#include <thread>

#include "car_messages.h"
#include "lan_finder.h"
#include "lan_server.h"
#include "lan_sock.h"
#include "lan_wire.h"
#include "race_mods.h"
#include "race_notices.h"

double lan_now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int64_t lan_now() { return (int64_t)lan_now_ms(); }

namespace {
const int kKnockMs = 700, kReachMs = 2500;      // the way by UDP is there while something came by it this lately
const int kTcpMs = 1500;                        // and the way by TCP moves (LAN_BEAT)
const int kPingMs = 5000, kSilentMs = 12000;    // the host answers each; this long without a word from it is a broken connection
const int kReachHostMs = 3000, kAnswerMs = 5000;            // for its computer to answer, and then its game
const int kAgainMs = 800, kReturnMs = 1500;     // back into a race: a try this often, and how long one takes at most
const size_t kMostCars = 256;                   // messages the game has not taken yet
const char *const kLostWords = "Connection lost: getting you back in...";
}   // namespace

// All of it is under one lock, which nobody holds while waiting. Where we are is `stage`; what the host has to hear of us is worked out from what is
// so (say_due) each time something changes, not kept as a list of things to send: after a broken connection the same function says it again.
struct LanClient::Impl {
    enum Stage { CLOSED, LOOKING, REACHING, GREETING, INSIDE, LOST };
    const LanSetup setup;
    std::mutex m;
    std::thread thread;
    bool stop = false;
    Stage stage = CLOSED;

    LanView view;
    bool fresh = true;                          // the game has not seen it
    std::deque<LanEvent> events;
    std::deque<LanCarSaid> cars;
    std::deque<LanNote> notes;

    std::string my_name = "Racer", my_car;
    bool wants_ready = true;
    int64_t touched_at = lan_now();

    LanSockPtr udp;
    LanFinder finder;
    std::unique_ptr<LanServer> server;          // of our own races; it outlasts each for a while
    std::string owner;                          // says to it that it is us

    // the connection to the host
    LanSockPtr tcp;
    LanAddr host_at;
    SayHello hello;                             // what we came with; of LAN_TO_RETURN: the place's ticket
    std::string in, out, key;
    int64_t since = 0;                          // the stage's beginning
    int64_t heard_at = 0, reached_at = 0, tcp_at = 0, knock_at = 0, ping_at = 0, pinged_at = 0;
    uint32_t ping_n = 0;
    std::vector<uint32_t> trips;                // the last pings' ways there and back, ms
    bool beating = false;                       // a LAN_BEAT is on its way
    std::vector<std::pair<LanSockPtr, int64_t>> farewell;       // closed once the host has read our last word

    // the place we keep
    int64_t hold_ms = 0, hold_until = 0, again_at = 0;
    bool host_answers = false;                  // it did, since the connection broke
    bool returning = false;                     // we are back: the lobby that comes says what happened meanwhile

    // the race
    uint32_t race = 0, my_edit = 0;
    int64_t lights_at = 0;
    bool over = false;                          // we are done with it: these words of ours
    SayDone over_words;
    std::vector<SayBotDone> bots_over;          // the computer's racers that are done with it, by our game's word,
    size_t said_bots = 0;                       // and how many of them the host has heard of, on this connection
    std::string last_word;                      // a finish said while nobody heard
    bool said_loaded = false, said_over = false, said_seat = false;     // on this connection
    SaySeat seat_told;
    int nonsense = 0;

    explicit Impl(const LanSetup &s) : setup(s), finder(s.port, s.here, s.fit)
    {
        std::random_device r;
        for (int i = 0; i < 4; i++) owner += std::to_string(r());
    }

    // ---- what the game sees ----------------------------------------------------------------------------------------------------------
    void show()
    {
        const bool on = stage == LOOKING || stage == REACHING || stage == GREETING || stage == INSIDE;
        view.link = on ? LanView::ON : stage == LOST ? LanView::TRYING : LanView::OFF;
        if (stage != INSIDE && stage != LOST) view.me = my_name;
        view.status = on ? "On the LAN as " + view.me : stage == LOST ? "Connecting to the host..." : "Not connected";
        view.lost = stage == LOST || returning;
        fresh = true;
    }
    void note(const std::string &text, LanNote::What what = LanNote::PAGES)
    {
        notes.push_back({what, text});
        if (notes.size() > 16) notes.pop_front();
        fprintf(stderr, "lan: %s\n", notice_plain(text).c_str());
    }
    void show_races()
    {
        view.races.clear();
        for (const LanFound &f : finder.races()) view.races.push_back({f.card, f.unfit});
        view.address_word = finder.address_word();
        fresh = true;
    }

    // ---- to the host -----------------------------------------------------------------------------------------------------------------
    void flush()
    {
        while (tcp && !out.empty()) {
            const int n = tcp->send(out.data(), out.size());
            if (n < 0) return broken();
            if (!n) return;
            out.erase(0, (size_t)n);
        }
    }
    void put(LanFrameKind kind, const void *data, size_t n)
    {
        if (!tcp) return;
        out += lan_frame(kind, data, n);
        if (stage >= GREETING) flush();
    }
    template <class T> void say(const T &message)
    {
        const std::string s = lan_word(message);
        put(LAN_WORD, s.data(), s.size());
    }
    // whatever the host should know of us and does not
    void say_due()
    {
        if (stage != INSIDE || !view.room.in) return;
        const LanRoom &r = view.room;
        if (view.racing && view.game >= LAN_LOADED && r.phase == LAN_LOADING && !said_loaded) said_loaded = true, say(SayLoaded{});
        while (r.phase == LAN_RACING && said_bots < bots_over.size()) say(bots_over[said_bots++]);
        if (over && r.phase == LAN_RACING && !said_over) said_over = true, say(over_words);
        if (r.phase != LAN_OPEN && r.slot >= 0) return;
        SaySeat s;
        s.car = my_car, s.here = view.game == LAN_AT_MENUS && view.at_pages;
        s.away = !r.hosts && r.slot >= 0 && wants_ready && lan_now() - touched_at >= setup.away_ms;
        s.ready = wants_ready && !s.away;
        if (!said_seat || !(s == seat_told)) said_seat = true, seat_told = s, say(s);
    }

    // ---- from place to place -----------------------------------------------------------------------------------------------------------
    void go(Stage to)
    {
        stage = to, since = lan_now();
        show();
    }
    void drop()
    {
        tcp.reset(), in.clear(), out.clear(), key.clear();
        reached_at = -1000000, beating = false;
    }
    void to_looking()
    {
        drop();
        if (!view.room.id.empty()) finder.forget(view.room.id);
        view.room = LanRoom();
        view.racing = returning = over = false, view.left = view.done = 0;
        lights_at = 0, last_word.clear(), bots_over.clear();
        show_races();
        go(LOOKING);
    }
    void reach(const LanAddr &to)
    {
        drop();
        finder.stop();
        host_at = to;
        tcp = lan_connect_begin(to);
        said_loaded = said_over = said_seat = false, said_bots = 0;
        go(REACHING);
        if (!tcp) not_reached();
    }
    void not_reached()
    {
        if (hello.aim == LAN_TO_RETURN) return try_again();
        if (hello.aim == LAN_TO_OPEN) note("The session could not be opened.");
        else note("No answer from " + host_at.text() + ": its firewall may not let the game through.");
        to_looking();
    }
    void try_again()
    {
        drop();
        again_at = lan_now() + kAgainMs;
        go(LOST);
    }
    // the connection is over, and it was not our wish
    void broken()
    {
        const bool inside = stage == INSIDE;
        if (hello.aim == LAN_TO_RETURN && !inside) return try_again();
        if (inside && view.room.in && hold_ms > 0) {
            hold_until = lan_now() + hold_ms, host_answers = false;
            note(kLostWords, LanNote::QUIET);          // (a line of its own says it: lan_words.h)
            try_again();
            again_at = lan_now() + 300;
            return;
        }
        note(inside ? "The connection to the host closed" : "The host closed the connection.");
        to_looking();
    }
    void place_gone()
    {
        if (view.racing) stop_race(host_answers ? "Your place in the race could not be kept" : "No connection to the host: the race is over");
        else note("Your place in the session could not be kept");
        to_looking();
    }
    // The race is over, for all of them or for us: our game leaves it (lan_race.cpp), in a moment if we drive, for the words over the race to be read.
    // Who does not drive reads them on the pages
    void stop_race(const std::string &words) { stop_race(words, words, LanNote::LATER); }
    void stop_race(const std::string &words, const std::string &on_pages, LanNote::What how)
    {
        view.game == LAN_DRIVES ? note(words, LanNote::RACE) : note(on_pages, how);
        events.push_back({LanEvent::STOP, {}});
        view.racing = false, lights_at = 0;
        fresh = true;
    }

    // ---- what the host says ------------------------------------------------------------------------------------------------------------
    void on_in(const TellIn &w)
    {
        view.me = w.name;
        key.assign((const char *)w.key, kLanKey);
        hello.aim = LAN_TO_RETURN, hello.ticket = w.place, hello.password.clear();       // what the next hello will be, should the connection break
        hold_ms = std::min<uint32_t>(w.hold_ms, 600000);
        returning = w.returned;
        ping_at = knock_at = 0, trips.clear();
        go(INSIDE);
    }
    void on_no(const std::string &why)
    {
        host_answers = true;
        if (stage == INSIDE) return;
        if (hello.aim == LAN_TO_RETURN) return place_gone();
        note(why);
        to_looking();
    }
    void on_room(const TellRoom &w)
    {
        LanRoom r;
        r.in = true, r.id = w.id, r.host = w.host, r.phase = w.phase, r.race = w.race;
        r.slot = w.slot >= 0 && w.slot < kLanSeats ? w.slot : -1, r.hosts = w.hosts, r.round = w.round, r.rounds = w.rounds;
        r.start_at = w.start_in ? lan_now() + std::min<uint32_t>(w.start_in, 600000) : 0;
        for (const LanSeat &s : w.seats)
            if (s.slot >= 0 && s.slot < kLanSeats && r.seats[s.slot].slot < 0) r.seats[s.slot] = s, ++(s.bot ? r.bots : r.taken);
        if (r.phase == LAN_RACING && r.race == race) for (const LanSeat &s : r.seats) if (s.slot >= 0 && s.done) view.done |= 1u << s.slot;
        for (const LanName &n : w.waiting) r.waiting.push_back(n.name);
        const LanRoom &was = view.room;
        // (a change of ours that the host has not heard of yet: ours stays on the page)
        const bool ahead = was.in && was.id == r.id && r.hosts && w.rules.edit < my_edit;
        r.rules = ahead ? was.rules : w.rules;
        if (!was.in || (r.phase == LAN_OPEN && was.phase != LAN_OPEN)) said_seat = false;
        view.room = r;
        fresh = true;
        if (returning) returned();
        race_behind_us();
        say_due();
    }
    // the lobby is open again, and our game is out of the race too
    void race_behind_us()
    {
        const bool in_it = view.game >= LAN_LOADS && view.game <= LAN_DRIVES;
        if (view.racing && view.room.in && view.room.phase == LAN_OPEN && !in_it) view.racing = false, view.left = 0, fresh = true;
    }
    // in our place again: what happened meanwhile
    void returned()
    {
        returning = false;
        note("You are back in.", view.racing ? LanNote::RACE : LanNote::PAGES);
        show();
        if (!view.racing) return;
        const LanRoom &r = view.room;
        if (r.phase == LAN_OPEN || r.race != race || r.slot < 0) {
            if (view.game >= LAN_LOADS && view.game <= LAN_DRIVES) stop_race("The race ended while you were away");
            view.racing = false;
            return;
        }
        for (int s = 0; s < kLanSeats; s++) if ((view.racers >> s & 1) && r.seats[s].slot < 0) view.left |= 1u << s;
        if (r.phase == LAN_RACING && view.game == LAN_LOADED && !lights_at) lights_at = lan_now();       // the start went by without us
        if (!last_word.empty()) put(LAN_CAR, last_word.data(), last_word.size()), last_word.clear();
    }
    void on_race(const TellRace &w)
    {
        uint32_t slots = 0;
        for (const LanSeat &s : w.seats) if (s.slot >= 0 && s.slot < kLanSeats) slots |= 1u << s.slot;
        if (!view.room.in || w.slot < 0 || w.slot >= kLanSeats || !(slots >> w.slot & 1) || !w.rules.laps) return;
        race = w.race;
        view.racing = true, view.racers = slots, view.left = view.done = 0, view.lights_until = 0;
        over = said_loaded = said_over = false, lights_at = 0;
        cars.clear(), last_word.clear(), bots_over.clear(), said_bots = 0;
        events.push_back({LanEvent::RACE, w});
        fresh = true;
    }
    void on_out(const std::string &words)
    {
        if (view.racing) stop_race(view.room.host + "\x03" "closed the session: the race is over", words, LanNote::ALERT);
        else note(words, LanNote::ALERT);
        to_looking();
    }
    void on_word(const std::string &data)
    {
        TellIn in_;
        TellNo no;
        TellRoom room;
        TellRace go_;
        TellLights lights;
        TellGone gone;
        TellOut out_;
        TellStop stop_;
        TellNote words;
        TellPong pong;
        if (lan_is(data, room)) on_room(room);
        else if (lan_is(data, pong)) {
            if (pong.n != ping_n || !pinged_at) return;
            trips.insert(trips.begin(), (uint32_t)std::max<int64_t>(1, lan_now() - pinged_at));
            if (trips.size() > 4) trips.pop_back();
            pinged_at = 0;
        } else if (lan_is(data, in_)) on_in(in_);
        else if (lan_is(data, no)) on_no(no.why);
        else if (lan_is(data, go_)) on_race(go_);
        else if (lan_is(data, lights)) {                        // half the quickest way there and back ago
            const int64_t late = trips.empty() ? 0 : *std::min_element(trips.begin(), trips.end()) / 2;
            if (view.racing) lights_at = lan_now() + std::max<int64_t>(0, std::min(lights.in_ms, 60000u) - late);
        } else if (lan_is(data, gone)) {
            if (gone.slot >= 0 && gone.slot < kLanSeats) view.left |= 1u << gone.slot;
            note(gone.who + '\x03' + gone.words, view.racing && view.game >= LAN_DRIVES ? LanNote::QUIET : LanNote::PAGES);
        } else if (lan_is(data, out_)) on_out(out_.words);
        else if (lan_is(data, stop_)) {
            const std::string why = stop_.who.empty() ? stop_.words : stop_.who + '\x03' + stop_.words;
            view.racing ? stop_race(why) : note(why, LanNote::LATER);
        } else if (lan_is(data, words)) note(words.who.empty() ? words.words : words.who + '\x03' + words.words, LanNote::LATER);
    }
    // another player's car: [slot][message]
    void on_car(const std::string &c)
    {
        if (c.size() < 3 || c.size() > kLanState || !view.racing) return;
        const uint32_t from = (uint8_t)c[0];
        if (from >= (uint32_t)kLanSeats || !(view.racers >> from & 1) || (int)from == view.room.slot) return;
        if (!car_message_sound((const uint8_t *)c.data() + 1, c.size() - 1)) {
            if (nonsense++ < 20) fprintf(stderr, "lan: slot %u sent a message that makes no sense: left out\n", from);
            return;
        }
        cars.push_back({c, lan_now_ms()});
        if (cars.size() <= kMostCars) return;
        // the game takes none (it loads, or is paused): the oldest place goes, not a finish
        const auto old = std::find_if(cars.begin(), cars.end(), [](const LanCarSaid &x) { return lan_is_place((const uint8_t *)x.message.data() + 1, x.message.size() - 1); });
        cars.erase(old == cars.end() ? cars.begin() : old);
    }

    // ---- the thread's --------------------------------------------------------------------------------------------------------------
    void read(int64_t t)
    {
        char part[16384];
        std::vector<std::string> places;
        const auto hand_over = [&] {
            lan_newest_places(places, 1);
            for (const std::string &c : places) on_car(c);
            places.clear();
        };
        const LanSockPtr s = tcp;                               // (a word may end this connection)
        for (int n; tcp == s && s && (n = s->receive(part, sizeof part)) != 0;) {
            if (n > 0) in.append(part, (size_t)n), heard_at = tcp_at = t;
            uint8_t kind;
            std::string data;
            int got = 0;
            while (tcp == s && (got = lan_next_frame(in, kind, data)) > 0) {
                if (kind == LAN_WORD) hand_over(), on_word(data);
                else if (kind == LAN_CAR) places.push_back(data);
                else if (kind == LAN_BEAT) beating = false;
            }
            if (tcp == s && (n < 0 || got < 0)) { hand_over(); return broken(); }
        }
        hand_over();
    }
    void packets(int64_t t)
    {
        uint8_t p[2048];
        LanAddr from;
        for (int n, k = 0; k < 256 && (n = udp->receive_from(from, p, sizeof p)) > 0; k++) {
            if (!lan_is_packet(p, (size_t)n)) continue;
            const char *rest = (const char *)p + 5;
            const size_t left = (size_t)n - 5;
            if (p[4] == LAN_HERE) {
                if (stage == LOOKING && finder.told(t, from, rest, left)) show_races();
            } else if (stage == INSIDE && from == host_at && left >= kLanKey && !memcmp(rest, key.data(), kLanKey)) {
                reached_at = heard_at = t;
                if (p[4] == LAN_PLACE_OF) on_car(std::string(rest + kLanKey, left - kLanKey));
            }
        }
    }
    void keep_the_ways_open(int64_t t)
    {
        if (t >= ping_at) {
            ping_at = t + kPingMs, pinged_at = t;
            say(SayPing{++ping_n, trips.empty() ? 0 : trips.front()});
        }
        if (stage != INSIDE || t < knock_at) return;
        knock_at = t + kKnockMs;
        const bool reached = t - reached_at < kReachMs;
        const std::string knock = lan_packet(LAN_KNOCK, key + (char)(reached ? 1 : 0));
        udp->send_to(host_at, knock.data(), knock.size());
        if (!reached && !beating) beating = true, put(LAN_BEAT, "", 0);
    }
    void tick(int64_t t)
    {
        for (auto &f : farewell) {
            char waste[4096];
            int n;
            while ((n = f.first->receive(waste, sizeof waste)) > 0) {}
            if (n < 0 || t > f.second) f.first.reset();
        }
        farewell.erase(std::remove_if(farewell.begin(), farewell.end(), [](const auto &f) { return !f.first; }), farewell.end());
        if (view.lights_until && t >= view.lights_until) view.lights_until = 0, fresh = true;
        switch (stage) {
        case CLOSED: break;
        case LOOKING: if (finder.tick(t, *udp)) show_races(); break;
        case REACHING: {
            const int there = lan_connected(*tcp);
            if (there > 0) {
                heard_at = tcp_at = t;
                go(GREETING);
                say(hello);
            } else if (there < 0 || t - since > (hello.aim == LAN_TO_RETURN ? kReturnMs : kReachHostMs)) not_reached();
            break;
        }
        case GREETING:
            if (t - since <= kAnswerMs) break;
            if (hello.aim == LAN_TO_RETURN) { try_again(); break; }
            note("The host did not answer");
            to_looking();
            break;
        case INSIDE:
            if (t - heard_at > kSilentMs) { broken(); break; }
            flush();
            if (stage == INSIDE) keep_the_ways_open(t);
            say_due();
            break;
        case LOST:
            if (t >= again_at && t < hold_until) hello.name = my_name, hello.car = my_car, reach(host_at);
            break;
        }
        if (hello.aim == LAN_TO_RETURN && (stage == LOST || stage == REACHING || stage == GREETING) && t >= hold_until) place_gone();
        if (lights_at && t >= lights_at) {
            lights_at = 0, view.lights_until = t + 1500, fresh = true;
            events.push_back({LanEvent::LIGHTS, {}});
        }
    }
    void run()
    {
        for (;;) {
            std::vector<LanWait> on;
            std::vector<LanSockPtr> held;
            bool networks;
            int ms = 20;
            {
                std::lock_guard<std::mutex> l(m);
                if (stop) return;
                held.push_back(udp), on.push_back({udp.get()});
                if (tcp && stage >= GREETING) held.push_back(tcp), on.push_back({tcp.get(), !out.empty()});
                if (lights_at) ms = (int)std::clamp<int64_t>(lights_at - lan_now(), 0, ms);
                networks = stage == LOOKING && finder.networks_due(lan_now());
            }
            if (networks) {                                     // (Windows takes its time over that)
                const std::vector<LanNetwork> list = setup.here ? std::vector<LanNetwork>() : lan_networks();
                std::lock_guard<std::mutex> l(m);
                finder.networks(lan_now(), list);
            }
            lan_wait(on, ms);
            std::lock_guard<std::mutex> l(m);
            const int64_t t = lan_now();
            packets(t);
            if (tcp && stage >= GREETING) read(t);
            tick(t);
        }
    }

    // ---- the player's wishes ------------------------------------------------------------------------------------------------------------
    void leave()
    {
        if (stage == INSIDE) {
            say(SayLeave{});
            if (stage == INSIDE && tcp) tcp->finish(), farewell.emplace_back(tcp, lan_now() + 1500);
        }
        if (stage != CLOSED && stage != LOOKING) to_looking();
    }
    bool hosts() const { return stage == INSIDE && view.room.in && view.room.phase == LAN_OPEN && view.room.hosts; }
    void come(LanAim aim, const std::string &ticket, const std::string &password, const LanAddr &to)
    {
        hello = SayHello();
        hello.fit = setup.fit, hello.pid = setup.pid, hello.name = my_name, hello.car = my_car;
        hello.aim = aim, hello.ticket = ticket, hello.password = password.substr(0, 16);
        wants_ready = true;
        touched_at = lan_now();
        reach(to);
    }
    void host(const LanRules &rules, const std::string &password)
    {
        leave();
        LanServerOptions o;
        o.port = setup.port, o.here = setup.here, o.owner = owner, o.fit = setup.fit, o.hold_ms = setup.hold_ms, o.load_ms = setup.load_ms;
        if (server && !server->stay()) server.reset();
        if (!server) server = LanServer::open(o);
        if (!server) return note("Port " + std::to_string(o.port) + " is taken: another game on this computer hosts already?");
        LanAddr at;
        at.ip = 0x7F000001u, at.port = setup.port;
        come(LAN_TO_OPEN, owner, password, at);
        if (stage != REACHING) return;
        hello.rules = rules;
        my_edit = hello.rules.edit = 1;
    }
    void enter(const std::string &id, const std::string &password)
    {
        for (const LanFound &f : finder.races()) {
            if (f.card.id != id) continue;
            if (!f.unfit.empty()) return note(lan_unfit_words(f.unfit), LanNote::ALERT);
            if (f.card.locked && password.empty()) return note("This session has a password.");
            const LanAddr at = f.at;
            leave();
            my_edit = 0;
            return come(LAN_TO_ENTER, id, password, at);
        }
        note("This session is not there any more.");
    }
    void change(const std::function<void(LanRules &)> &how)
    {
        if (!hosts()) return;
        how(view.room.rules);
        my_edit = view.room.rules.edit = std::max(my_edit, view.room.rules.edit) + 1;
        fresh = true;
        say(SayRules{view.room.rules});
    }
};

LanClient::LanClient(const LanSetup &setup) : d(new Impl(setup)) {}
LanClient::~LanClient() { close(); }
void LanClient::open()
{
    if (d->thread.joinable()) return;
    d->udp = lan_udp(0, d->setup.here);
    if (!d->udp) return d->note("No network on this computer");
    d->stop = false;
    d->go(Impl::LOOKING);
    d->thread = std::thread([p = d.get()] { p->run(); });
}
void LanClient::close()
{
    if (!d->thread.joinable()) return;
    LanSockPtr last;
    {
        std::lock_guard<std::mutex> l(d->m);
        d->leave();
        d->stop = true;
    }
    d->thread.join();
    if (!d->farewell.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(50));       // (our leaving is read)
    d->farewell.clear(), d->events.clear(), d->cars.clear();
    d->udp.reset();
    d->go(Impl::CLOSED);
}

#define LOCKED std::lock_guard<std::mutex> l(d->m)
void LanClient::name(const std::string &text) { LOCKED; d->my_name = text; d->show(); }
void LanClient::address(const std::string &text) { LOCKED; d->finder.address = text; }
void LanClient::host(const LanRules &rules, const std::string &password) { LOCKED; if (d->stage != Impl::CLOSED) d->host(rules, password); }
void LanClient::enter(const std::string &race, const std::string &password) { LOCKED; if (d->stage != Impl::CLOSED) d->enter(race, password); }
void LanClient::leave() { LOCKED; d->leave(); }
void LanClient::ready(bool yes) { LOCKED; d->wants_ready = yes; d->say_due(); }
void LanClient::car(const std::string &text) { LOCKED; d->my_car = text; d->say_due(); }
void LanClient::change(const std::function<void(LanRules &)> &how) { LOCKED; d->change(how); }
void LanClient::start() { LOCKED; if (d->hosts()) d->say(SayStart{}); }
void LanClient::remove(int slot)
{
    LOCKED;
    if (d->stage == Impl::INSIDE && slot >= 0 && slot < kLanSeats && d->view.room.seats[slot].slot >= 0) d->say(SayRemove{slot, d->view.room.seats[slot].name});
}
void LanClient::enough() { LOCKED; if (d->hosts()) d->say(SayEnough{}); }
void LanClient::touched() { LOCKED; d->touched_at = lan_now(); }
void LanClient::at(LanGame state, bool at_pages)
{
    LOCKED;
    if (state == d->view.game && at_pages == d->view.at_pages) return;
    d->view.game = state, d->view.at_pages = at_pages, d->fresh = true;
    d->race_behind_us();
    d->say_due();
}
void LanClient::done(uint32_t finish, uint32_t progress, bool quit)
{
    LOCKED;
    if (!d->view.racing) return;
    d->over = true, d->over_words.finish = finish, d->over_words.progress = progress, d->over_words.quit = quit;
    d->say_due();
}
void LanClient::bot_done(int slot, uint32_t finish, uint32_t progress)
{
    LOCKED;
    if (!d->view.racing || std::any_of(d->bots_over.begin(), d->bots_over.end(), [slot](const SayBotDone &b) { return b.slot == slot; })) return;
    SayBotDone b;
    b.slot = slot, b.finish = finish, b.progress = progress;
    d->bots_over.push_back(b);
    d->say_due();
}
void LanClient::send(const void *message, size_t n)
{
    LOCKED;
    if (!d->view.racing || n < 2 || n > kLanState) return;
    const bool place = lan_is_place((const uint8_t *)message, n);      // only the newest is worth anything
    if (d->stage != Impl::INSIDE || !d->view.room.in) {
        if (*(const uint8_t *)message == MSG_FINISH) d->last_word.assign((const char *)message, n);
        return;
    }
    const int64_t t = lan_now();
    if (place && t - d->reached_at < kReachMs) {
        const std::string packet = lan_packet(LAN_PLACE, d->key + (char)1 + std::string((const char *)message, n));
        d->udp->send_to(d->host_at, packet.data(), packet.size());
    } else if (!place || (t - d->tcp_at < kTcpMs && d->out.empty())) d->put(LAN_CAR, message, n);        // (stuck: it would come seconds later)
}
bool LanClient::look(LanView &view)
{
    LOCKED;
    if (!d->fresh) return false;
    d->fresh = false;
    view = d->view;
    return true;
}
bool LanClient::next(LanEvent &event)
{
    LOCKED;
    if (d->events.empty()) return false;
    event = std::move(d->events.front());
    d->events.pop_front();
    return true;
}
bool LanClient::next(LanNote &note)
{
    LOCKED;
    if (d->notes.empty()) return false;
    note = std::move(d->notes.front());
    d->notes.pop_front();
    return true;
}
bool LanClient::next(LanCarSaid &said)
{
    LOCKED;
    if (d->cars.empty()) return false;
    said = std::move(d->cars.front());
    d->cars.pop_front();
    return true;
}
