#include "lan_choice.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>

#include "hw.h"
#include "lan_wire.h"
#include "pcmenu.h"
#include "race_mods.h"

namespace {
const u32 kGp = 0x3358f0;
const int kDiscCars = 64;                       // types from there on are the port's extra ones (alpha_editions.h)
const int kBus = 52;                            // too heavy for the game's driving: it flies off the track

// ---- the game's table of cars: CarTypeInfo, a record each
const u32 kRecord = 1376, kAvailable = 64, kClass = 230, kUse = 1336;           // kUse: 0 a race car, 1 the police's, 2 the traffic's
u32 record(int type) { const u32 table = LW(kGp - 20616); return table && type >= 0 && type < (int)pc_car_types() ? table + (u32)type * kRecord : 0; }

enum Kind { RACE_CAR, NFS_EDITION, POLICE_CAR, TRAFFIC_CAR, NO_RACER };
// By the type's number: the record's use says less (the police's Mustang is a race car there), and the names are the language's
Kind kind_of(int type)
{
    if (type == kBus) return NO_RACER;
    if (type >= 49 && type < kDiscCars) return TRAFFIC_CAR;
    if (type == 4 || (type >= 31 && type <= 34)) return POLICE_CAR;
    const uint64_t nfs = 1ull << 1 | 1ull << 3 | 1ull << 6 | 1ull << 8 | 1ull << 10 | 1ull << 12 | 1ull << 14 | 1ull << 16 | 1ull << 18 | 1ull << 24 | 1ull << 26 |
                         1ull << 28 | 1ull << 30 | 1ull << 36 | 1ull << 38 | 1ull << 40 | 1ull << 42 | 1ull << 44 | 1ull << 46 | 1ull << 48;
    return type >= kDiscCars || (nfs >> type & 1) ? NFS_EDITION : RACE_CAR;
}

// ---- paints: CarTypeInfo::GetNumAvailableSkins and GetAvailableSkin. They give a police car one alone; asked as of a race car it has its two
u32 ask_paints(u32 fn, int type, u32 i)
{
    const u32 car = record(type);
    if (!car) return 0;
    const u32 use = LW(car + kUse);
    if (use == 1) SW(car + kUse, 0);
    const u32 answer = pc_call(fn, car, i);
    SW(car + kUse, use);
    return answer;
}
u32 disc_paints(int type) { return ask_paints(0x1884b8, type, 0); }
// the game's numbers of a car's paints: the disc's, then the extra ones
std::vector<u32> skins(int type, bool extras)
{
    std::vector<u32> v;
    for (u32 i = 0, n = std::min(disc_paints(type), 32u); i < n; i++) v.push_back(ask_paints(0x1884d8, type, i));
    if (extras && type < kDiscCars)
        for (u32 i = 0; const u32 skin = pc_extra_paint((u32)type, i); i++) v.push_back(skin);
    return v;
}

// ---- a race's number picks: the same in every game of it
struct Dice {
    uint32_t state;
    uint32_t operator()(size_t sides)
    {
        state = state * 1664525u + 1013904223u;
        uint32_t x = state;
        x = (x ^ x >> 16) * 0x45d9f3bu;
        return (x ^ x >> 15) % (uint32_t)sides;
    }
    template <class T> void shuffle(std::vector<T> &v) { for (size_t i = v.size(); i > 1; i--) std::swap(v[i - 1], v[(*this)(i)]); }
};

const char kNfsMark[] = ": NFS";
bool ends_with(const std::string &s, const std::string &end) { return s.size() > end.size() && !s.compare(s.size() - end.size(), end.size(), end); }
}   // namespace

// ---- tracks ----------------------------------------------------------------------------------------------------------------------------------------
static int last_track() { return (int)LW(kGp - 21944); }
static std::string track_record_name(int n)             // GetTrackInfo's record begins with it: "Coastal Parklands T1"
{
    const u32 info = n >= 1 && n <= last_track() ? pc_call(0x153420, (u32)n) : 0;
    const std::string s = info ? pc_str(info) : "";
    return s.size() >= 2 && s[0] >= ' ' && s[1] >= ' ' ? s : "";
}
bool lan_track(int n) { return !track_record_name(n).empty(); }
std::string lan_track_name(int n)
{
    std::string s = track_record_name(n);
    if (s.empty()) return "Track " + std::to_string(n);
    size_t digits = s.size();
    while (digits && isdigit((unsigned char)s[digits - 1])) digits--;
    if (digits < s.size() && digits > 2 && s.compare(digits - 2, 2, " T") == 0) s.resize(digits - 2);
    return s;
}
bool lan_track_there(int n) { return lan_track(n) && LB(pc_call(0x153420, (u32)n) + 67); }           // TrackInfo::Point2Point
int lan_track_beside(int n, int way, bool round)
{
    const int last = std::max(last_track(), 1);
    for (int tries = 0; tries <= last; tries++) {
        n = way < 0 ? (n <= 1 ? last : n - 1) : (n >= last ? 1 : n + 1);
        if (lan_track(n) && !(round && lan_track_there(n))) break;
    }
    return n;
}
// The game's own Knockout and Tournament of random tracks: the chosen one first, then the others in any order, each this or that way round
void lan_plan(LanRules &r, uint32_t seed)
{
    if (!lan_series(r.kind)) return r.stops.clear();
    const LanStop first = {r.track, r.tn, r.rev, r.there};
    const auto is_first = [&](const LanStop &s) { return s.tn == first.tn; };
    std::vector<LanStop> &stops = r.stops;
    const bool all_same = !stops.empty() && std::all_of(stops.begin(), stops.end(), [&](const LanStop &s) { return s.tn == stops[0].tn; });
    if (r.same) return stops.assign(kLanMostRaces, first);
    if (stops.size() == kLanMostRaces && !all_same && std::none_of(stops.begin() + 1, stops.end(), is_first)) { stops[0] = first; return; }
    Dice dice{seed};
    std::vector<int> tracks;
    for (int n = 1; n <= last_track(); n++) if (lan_track(n) && n != (int)r.tn) tracks.push_back(n);
    dice.shuffle(tracks);
    stops.assign(1, first);
    for (size_t i = 0; stops.size() < kLanMostRaces; i++) {
        if (tracks.empty()) stops.push_back(first);
        else stops.push_back({lan_track_name(tracks[i % tracks.size()]), (uint32_t)tracks[i % tracks.size()], dice(2) == 1, lan_track_there(tracks[i % tracks.size()])});
    }
}

// ---- cars ------------------------------------------------------------------------------------------------------------------------------------------
LanCar lan_car_of(const std::string &all)
{
    const std::string word = all.substr(0, all.find('/'));
    int type = -1, paint = -1, end = 0;
    const char *s = word.c_str();
    if (sscanf(s, "t%3d%n", &type, &end) != 1) return {};
    if (s[end] && (sscanf(s += end, "s%3d%n", &paint, &end) != 1 || s[end])) return {};
    if (type < 0 || paint < -1) return {};
    return {type, paint};
}
LanCar lan_police_of(const std::string &all)
{
    const size_t at = all.find('/');
    return at == std::string::npos ? LanCar() : lan_car_of(all.substr(at + 1));
}
std::string lan_word_of(const LanCar &car, const LanCar &police)
{
    return (car.type < 0 ? "" : "t" + std::to_string(car.type) + (car.paint < 0 ? "" : "s" + std::to_string(car.paint))) + (police.type < 0 ? "" : "/" + lan_word_of(police));
}

const char *lan_class_name(int cls)
{
    static const char *const kNames[] = {"All", "Class 1", "Class 2", "Class 3", "Class 4", "Class 5", nullptr, "NFS Editions", "Police"};
    return lan_class(cls) ? kNames[cls] : kNames[LAN_ANY_CLASS];
}
bool lan_class(int cls) { return cls >= LAN_ANY_CLASS && cls <= LAN_POLICE && cls != 6; }
int lan_class_beside(int cls, int way)
{
    static const int kOrder[] = {LAN_ANY_CLASS, 1, 2, 3, 4, 5, LAN_NFS, LAN_POLICE};
    const int n = (int)(sizeof kOrder / sizeof *kOrder), at = (int)(std::find(kOrder, kOrder + n, cls) - kOrder) % n;
    return kOrder[(at + (way < 0 ? n - 1 : 1)) % n];
}
// Any: every race car, and the traffic's with the mod that makes racers of them (Extras > Playable Traffic Cars), the police's only where the host
// asked for them. An NFS edition is in its car's class as well (its tuning is the game's, not the maker's)
bool lan_in_class(int type, int cls)
{
    const u32 car = record(type);
    const Kind kind = kind_of(type);
    if (!car) return false;
    if (cls == LAN_NFS) return kind == NFS_EDITION;
    if (cls == LAN_POLICE) return kind == POLICE_CAR;
    if (cls == LAN_ANY_CLASS && kind == TRAFFIC_CAR) return traffic_playable();
    return (kind == RACE_CAR || kind == NFS_EDITION) && (cls == LAN_ANY_CLASS || LB(car + kClass) + 1 == cls);
}

std::vector<int> lan_cars(int cls, bool extras)
{
    std::vector<int> v;
    for (int type = 0; const u32 car = record(type); type++)
        if (type < kDiscCars ? LW(car + kUse) <= 2 && LB(car + kAvailable) && lan_in_class(type, cls) : extras && lan_in_class(type, cls)) v.push_back(type);
    return v;
}

std::string lan_car_name(int type)
{
    const u32 car = record(type);
    if (!car) return "";
    if (const char *ours = traffic_name(type)) return ours;             // (the game has no name for them)
    std::string s = pc_str(pc_call(0x187eb8, car));                         // CarTypeInfo::GetFullName
    const Kind kind = kind_of(type);
    if (kind == POLICE_CAR && !s.compare(0, 8, "Pursuit ")) s.erase(0, 8);  // (its class says so, and the rows are narrow)
    if (kind == NFS_EDITION && s.find("NFS") == std::string::npos) s += kNfsMark;       // (German: the car's name alone)
    return s;
}
// The maker goes, and an NFS edition is marked in one way: the game has "Dodge Viper GTS: NFS", "Dodge Viper GTS : NFS" (French) and
// "NFS-Dodge Viper GTS" (German)
std::string lan_car_model(int type)
{
    std::string s = lan_car_name(type);
    const Kind kind = kind_of(type);
    if (kind != RACE_CAR && kind != NFS_EDITION) return s;
    for (const char *mark : {"NFS-", "NFS "}) if (!s.compare(0, 4, mark)) s.erase(0, 4);
    if (ends_with(s, kNfsMark)) s.resize(s.size() - (sizeof kNfsMark - 1));
    if (ends_with(s, " ")) s.pop_back();
    const std::string two_words = "Aston Martin ";
    const size_t maker = !s.compare(0, two_words.size(), two_words) ? two_words.size() : s.find(' ') + 1;       // (no space: npos + 1, none goes)
    return s.substr(maker) + (kind == NFS_EDITION ? kNfsMark : "");
}

// GetSkinInfo's record has a paint's name at +8 ("Quicksilver Metallic"). The police's are "Police" or "Black", both: what differs is the signs on the
// doors; the traffic's are all "Metal": ours. Two alike get a number
std::vector<std::string> lan_paints(int type, bool extras)
{
    static std::map<std::pair<int, bool>, std::vector<std::string>> known;
    std::vector<std::string> &names = known[{type, extras}];
    if (!names.empty()) return names;
    std::map<std::string, int> times;
    for (const u32 skin : skins(type, extras)) {
        const std::string number = std::to_string(names.size() + 1);
        const u32 info = pc_call(0x188180, (u32)type, skin, 1);
        std::string s = info ? pc_str(info + 8).substr(0, 32) : "";
        if (const char *ours = traffic_paint(type, (int)skin)) s = ours;
        if (kind_of(type) == POLICE_CAR) s = "Markings " + number;
        if (s.empty() || std::any_of(s.begin(), s.end(), [](char c) { return c < ' ' || c > '~'; })) s = "Colour " + number;
        const int n = ++times[s];
        names.push_back(n > 1 ? s + " " + std::to_string(n) : s);
    }
    return names;
}

// ---- who gets what ---------------------------------------------------------------------------------------------------------------------------------
// The player's own choice, or the host's for everybody in the player's paint, when it is one of the race's. Else the race's number deals the cars of
// the race's class round: a different one for each slot, while there are enough. Not what the game has put there: in the player's own place that is
// the car of their last Quick Race, and each game has another
LanRide lan_ride(const LanRules &rules, uint32_t seed, int slot, const std::string &word, bool police)
{
    if (police) {                               // out of the police's own cars, whatever the others race
        LanRules theirs;
        theirs.cls = LAN_POLICE;
        return lan_ride(theirs, seed, slot, lan_word_of(lan_police_of(word)));
    }
    const bool extras = rules.mods & OPT_CARS;
    LanCar want = lan_car_of(word);
    if (const LanCar all = lan_car_of(rules.car_for_all); all.type >= 0) want.type = all.type;
    LanRide ride;
    ride.chosen = want.type >= 0 && (want.type < kDiscCars || extras) && lan_in_class(want.type, (int)rules.cls);
    if (ride.chosen) ride.type = (u32)want.type;
    else {
        std::vector<int> deck;
        for (const int cls : {(int)rules.cls, (int)LAN_ANY_CLASS}) {
            for (int type = 0; type < kDiscCars; type++) {
                const u32 car = record(type);
                if (car && LB(car + kAvailable) && (cls ? lan_in_class(type, cls) : LW(car + kUse) == 0)) deck.push_back(type);
            }
            if (!deck.empty()) break;
        }
        if (deck.empty()) return ride;
        Dice{seed * 31 + 7}.shuffle(deck);
        ride.type = (u32)deck[(size_t)slot % deck.size()];
        want.paint = -1;
    }
    const std::vector<u32> all = skins((int)ride.type, extras);
    if (all.empty()) return ride;
    Dice dice{seed ^ (uint32_t)(slot + 1) * 0x9e3779b9u};
    const size_t disc = std::max(disc_paints((int)ride.type), 1u);
    ride.skin = want.paint >= 0 && (size_t)want.paint < all.size() ? all[(size_t)want.paint] : all[dice(std::min(disc, all.size()))];
    return ride;
}
// Three kinds by turns, each time in another of the kind's paints
LanRide lan_traffic_ride(uint32_t seed, int k, uint32_t was)
{
    LanRide ride;
    ride.type = was;
    std::vector<int> kinds;
    const u32 use = record((int)was) ? LW(record((int)was) + kUse) : 2;
    for (int type = 49; type < kDiscCars; type++)
        if (const u32 car = record(type); car && type != kBus && LW(car + kUse) == use && LB(car + kAvailable)) kinds.push_back(type);
    if (!kinds.empty()) {
        Dice{seed * 17 + 3}.shuffle(kinds);
        ride.type = (u32)kinds[(size_t)k % std::min<size_t>(kinds.size(), 3)];
    }
    const std::vector<u32> all = skins((int)ride.type, false);
    if (!all.empty()) ride.skin = all[(Dice{seed ^ (ride.type + 77)}(all.size()) + (size_t)k / 3) % all.size()];
    return ride;
}

// The cars by their numbers, as the messages name them, and the tracks: a mod may have others. Not how the cars drive: each game drives its own
std::string lan_fit()
{
    uint32_t sum = 2166136261u;
    const auto add = [&](uint32_t v) { sum = (sum ^ (v & 255)) * 16777619u; };
    for (int type = 0; type < kDiscCars; type++) {
        const u32 car = record(type);
        if (!car || !LB(car + kAvailable)) continue;
        add((uint32_t)type), add(LW(car + kUse)), add(LB(car + kClass));
        for (const char c : pc_str(car)) add((uint8_t)c);
    }
    char s[48];
    snprintf(s, sizeof s, "%d:%08x:%d%s", kLanProtocol, sum, last_track(), traffic_playable() ? kFitTraffic : "");
    return s;
}
