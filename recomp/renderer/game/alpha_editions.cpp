// Extras, Extra Cars & Liveries: the BMW M5 and Z8 NFS Editions (release repo issue 73). The released game lost the two cars and kept what
// goes with them: names, logos, icons, wheels. A car is a line of the game's table (CarTypeInfo), and all 64 lines are taken.
//
// The table is reached by one pointer, so as the game reads it from the disc it gets another in our memory, with two more lines: 64 and 65.
// A line is the ordinary car's with what the disc's 21 NFS Editions differ in: the mark (the game itself gives such a car 5 % more torque and
// a 3 % higher limiter by it) and the upper half of the torque curve, by the middle of what theirs is higher by. A0.98's own two had the
// ordinary cars' numbers, as all its NFS Editions had. The liveries are A0.98's; the M5 has a second paint, gold: the disc has a ninth picture
// of the M5 no paint names, and the square for its NFS Edition is of that colour (2026-12-30, alpha_cars.cpp).
//
// What goes through all cars counts to 64 and is left so: opponents, traffic, police, the career and its rewards, the demos never meet the
// two. The player's list of cars gets them after the game has made it, where cars are chosen freely: not in the career, not for the cop.
//
// A save knows 64 cars, so none of the two is ever in Fred, which is the save: a ride there is the ordinary car in a paint only its NFS
// Edition has, and is read back as the NFS Edition. A replay keeps the same pair. A record is kept as the ordinary car's, and
// alpha_records.ini, beside save.dat, says which were set in an NFS Edition. So any other version of the port, or a PS2, reads all of it.
//
// They are in the table whatever the row says, like the paints. The row says only whether the list has them.
#include "game/alpha_editions.h"

#include <filesystem>
#include <string>
#include <vector>

#include "lan.h"

std::string pc_profile_dir_now();       // pcsettings.cpp: the folder of the profile in use, empty with none

namespace game {
namespace {

// CarTypeInfo
constexpr u32 kFast = 228, kPaintCount = 229, kTorque = 704, kChance = 1312, kType = 1332, kLock = 1340, kCopLock = 1344, kPaints = 1348,
    kPaintDefault = 1364, kNames = 1368, kPaintsMost = 10;
constexpr u32 kLocked = 3;                                          // eCAR_LOCKED_INVISIBLE
constexpr u32 kNamesAll = 0x30d578, kNamesBytes = 28, kNamesCount = 50, kNamesFull = 20, kNamesShort = 24;      // CarLanguageInfoTable
constexpr u32 kSpeedsBytes = 148, kSpeedsTable = 128;               // AccelerationTable, its Table
constexpr u32 kStatusBytes = 24, kStatusPaints = 4, kStatusCount = 16;                                          // CarStatus
constexpr u32 kRidePaint = 5, kRideBytes = 8, kModes = 11;          // RideInfo
constexpr u32 kFredGame = 0x1072c, kFredPlayers = 0x10738, kFredPlayerBytes = 1744;
constexpr u32 kListNow = 0, kListTotal = 4, kListOpen = 8, kListHead = 12;                                      // VisibleCarSet
constexpr u32 kCarNext = 0, kCarPrevious = 4, kCarOpen = 16, kCarPaint = 20, kCarBytesInList = 32;                              // VisibleCar
constexpr u32 kSelectorScreen = 32;

// in our memory, after the paints
constexpr u32 kCars = EXT_BASE + kAlphaCarsOff + kAlphaPaintsRoom, kCount = sizeof kEditions / sizeof *kEditions;
constexpr u32 kSpeeds = kCars + 0x17000, kWords = kSpeeds + 0x200, kStatus = kWords + 0x100, kRides = kStatus + 0x100, kOurEnd = kRides + 0x100;
static_assert(kCars + (kDiscCars + kCount) * kCarBytes <= kSpeeds && kSpeedsBytes * kCount <= 0x200 && kNamesBytes * kCount <= 0x100);
static_assert(kStatusBytes * kCount <= 0x100 && 2 * kModes * kRideBytes <= 0x100 && kOurEnd <= EXT_BASE + kAlphaCarsOff + kAlphaCarsRoom);

bool g_added;

bool named(u32 car, const char *name) { return !strncmp(reinterpret_cast<const char *>(host(car)), name, 32); }

const Edition *edition(u32 type)
{
    return g_added && type >= kDiscCars && type < kDiscCars + kCount ? &kEditions[type - kDiscCars] : nullptr;
}
u32 line_of(const Edition &e) { return kCars + e.type * kCarBytes; }
u32 paint_of(const Edition &e) { return LW(line_of(e) + kPaintDefault); }           // the one it comes in, 0 until the table of paints is read
bool has_paint(const Edition &e, u32 paint)
{
    for (u32 i = 0; i < LB(line_of(e) + kPaintCount); ++i)
        if (LB(line_of(e) + kPaints + i) == paint) return true;
    return false;
}

void make(const Edition &e, u32 index)
{
    const u32 car = line_of(e), names = kWords + index * kNamesBytes, speeds = kSpeeds + index * kSpeedsBytes;
    memcpy(host(car), host(kCars + e.base * kCarBytes), kCarBytes);
    memset(host(car), 0, 32);
    memcpy(host(car), e.name, strlen(e.name));
    SB(car + kFast, 1);
    for (u32 i = 0; i < 4; ++i) write_float(car + kTorque + (5 + i) * 4, read_float(car + kTorque + (5 + i) * 4) * e.torque[i]);
    memset(host(car + kChance), 0, 5 * 4);
    SW(car + kType, e.type);
    SW(car + kLock, 0);
    SW(car + kCopLock, kLocked);
    memset(host(car + kPaints), 0, kPaintsMost);
    SB(car + kPaintCount, 0);
    SW(car + kPaintDefault, 0);

    for (u32 i = 0; i < kNamesCount; ++i)
        if (LW(kNamesAll + i * kNamesBytes) == e.base) memcpy(host(names), host(kNamesAll + i * kNamesBytes), kNamesBytes);
    SW(names, e.type);
    SW(names + kNamesFull, e.full_name);
    SW(names + kNamesShort, e.short_name);
    SW(car + kNames, names);

    call(fn::AccelerationTable, {speeds});
    call(fn::MakeAccelerationTable, {speeds + kSpeedsTable, car});
}

// ---- the list of cars ----------------------------------------------------------------------------------------------------------------------

// The game has just made a player's list. The two go to its end, and the game sorts it as it always does: with the other NFS Editions, by class.
void add_to_list(u32 list, u32 player)
{
    const u32 ride = call(fn::GetSelectedRideInfo, {player, LW(var::Fred + kFredGame)}), chosen = ride ? LW(ride) : 0;
    for (u32 i = 0; i < kCount; ++i) {
        const Edition &e = kEditions[i];
        const u32 status = kStatus + i * kStatusBytes, node = paint_of(e) ? call(fn::bMalloc, {kCarBytesInList, 0}) : 0;
        if (!node) continue;
        memset(host(node), 0, kCarBytesInList);
        memset(host(status), 0, kStatusBytes);          // open, no dash
        memcpy(host(status + kStatusPaints), host(line_of(e) + kPaints), kPaintsMost);
        SW(status + kStatusCount, LB(line_of(e) + kPaintCount));
        const u32 total = LW(list + kListTotal), head = list + kListHead, last = LW(head + kCarPrevious);
        call(fn::VisibleCar, {node, e.type, status, total});
        SW(node + kCarOpen, 1);
        SW(node + kCarNext, head), SW(node + kCarPrevious, last);
        SW(last + kCarNext, node), SW(head + kCarPrevious, node);
        SW(list + kListTotal, total + 1);
        SW(list + kListOpen, LW(list + kListOpen) + 1);
        if (chosen != e.type) continue;
        SW(list + kListNow, node);
        for (u32 k = 0; k < LW(status + kStatusCount); ++k)
            if (LB(status + kStatusPaints + k) == LB(ride + kRidePaint)) SW(node + kCarPaint, k);
    }
    call(fn::SortVisibleCarList, {list});
}

// ---- records ------------------------------------------------------------------------------------------------------------------------------

// Fred's table of records: 1440 lists of the five best times, then 160 of the five best laps; a line is the time, the player's name's number, the car
constexpr u32 kRecords = var::Fred + 0x6b8, kLapsFrom = 7200, kRecordCount = 8000, kRecordBytes = 8, kRecordName = 4, kRecordCar = 6, kInList = 5;
constexpr u32 kPlayerNames = var::Fred + 0x100b8, kPlayerNameBytes = 12, kPlayerNameCount = 128;

struct Mark {
    u32 list = 0, time = 0;
    const Edition *car = nullptr;
    std::string player;
};
std::vector<Mark> g_marks;

std::string record_player(u32 line)
{
    const u32 n = LH(line + kRecordName);
    if (n >= kPlayerNameCount) return {};
    const char *name = reinterpret_cast<const char *>(host(kPlayerNames + n * kPlayerNameBytes));
    return std::string(name, strnlen(name, kPlayerNameBytes));
}

// The lines the marks are of, each mark's own: lists change as better times come, and another version of the port may have changed them.
std::vector<u32> marked_lines()
{
    std::vector<u32> lines;
    for (const Mark &m : g_marks) {
        u32 found = 0;
        for (u32 i = 0; i < kInList && !found; ++i) {
            const u32 line = kRecords + (m.list * kInList + i) * kRecordBytes;
            if (LW(line) != m.time || LH(line + kRecordCar) != m.car->base || record_player(line) != m.player) continue;
            bool taken = false;
            for (const u32 other : lines) taken = taken || other == line;
            if (!taken) found = line;
        }
        lines.push_back(found);
    }
    return lines;
}

void read_marks()
{
    static std::string from;
    static bool read;
    const std::string folder = pc_profile_dir_now();
    if (read && folder == from) return;
    read = true, from = folder;
    g_marks.clear();
    FILE *f = folder.empty() ? nullptr : fopen((folder + "/alpha_records.ini").c_str(), "rb");
    if (!f) return;
    char text[200];
    while (fgets(text, sizeof text, f)) {
        char kind[8] = {}, car[16] = {};
        unsigned list = 0, time = 0;
        int name = 0;
        text[strcspn(text, "\r\n")] = 0;
        if (sscanf(text, "%7s %u %u %15s %n", kind, &list, &time, car, &name) < 4 || !name) continue;
        const bool lap = !strcmp(kind, "lap");
        if ((!lap && strcmp(kind, "race")) || list >= (lap ? kRecordCount - kLapsFrom : kLapsFrom) / kInList) continue;
        for (const Edition &e : kEditions)
            if (!strcmp(car, e.name)) g_marks.push_back({list + (lap ? kLapsFrom / kInList : 0), time, &e, text + name});
    }
    fclose(f);
}

void write_marks()
{
    const std::string folder = pc_profile_dir_now();
    std::error_code error;
    if (folder.empty() || !std::filesystem::is_directory(folder, error)) return;
    const std::string path = folder + "/alpha_records.ini", part = path + ".part";
    FILE *f = fopen(part.c_str(), "wb");
    if (!f) return;
    fprintf(f, "; The records of this profile that were set in the BMW M5 and Z8 NFS Editions (Options > Extras > Extra Cars & Liveries).\n"
               "; save.dat has them as the ordinary cars'. Which list of records, the time as save.dat has it, the car, the player.\n");
    for (const Mark &m : g_marks) {
        const bool lap = m.list >= kLapsFrom / kInList;
        fprintf(f, "%s %u %u %s %s\n", lap ? "lap" : "race", m.list - (lap ? kLapsFrom / kInList : 0), m.time, m.car->name, m.player.c_str());
    }
    const bool whole = fclose(f) == 0;
    if (whole) std::filesystem::rename(part, path, error);
    if (!whole || error) std::filesystem::remove(part, error);
}

// The game has just written a race's records, the car as it is in its memory.
void keep_records()
{
    std::vector<Mark> made;
    for (u32 i = 0; i < kRecordCount; ++i) {
        const u32 line = kRecords + i * kRecordBytes;
        const Edition *e = edition(LH(line + kRecordCar));
        if (!e) continue;
        SH(line + kRecordCar, static_cast<u16>(e->base));
        made.push_back({i / kInList, LW(line), e, record_player(line)});
    }
    if (made.empty()) return;
    read_marks();
    g_marks.insert(g_marks.end(), made.begin(), made.end());
    const std::vector<u32> lines = marked_lines();
    std::vector<Mark> there;
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (lines[i]) there.push_back(g_marks[i]);
    g_marks.swap(there);
    write_marks();
}

// A screen of records is made: it reads each line's car, which is the NFS Edition for as long as that takes.
void show_records(Ctx &c, Hooked orig)
{
    read_marks();
    const std::vector<u32> lines = marked_lines();
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (lines[i]) SH(lines[i] + kRecordCar, static_cast<u16>(g_marks[i].car->type));
    orig(c);
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (lines[i]) SH(lines[i] + kRecordCar, static_cast<u16>(g_marks[i].car->base));
}

} // namespace

void add_editions()
{
    g_added = false;
    const u32 disc = LW(var::CarTypeInfoArray);
    if (!disc) return;
    for (const Edition &e : kEditions)
        if (!named(disc + e.base * kCarBytes, e.base_name)) return;         // a disc with another table of cars
    if (!ext_commit(kAlphaCarsOff, kAlphaCarsRoom)) return;
    memset(host(kCars), 0, kOurEnd - kCars);
    memcpy(host(kCars), host(disc), kDiscCars * kCarBytes);
    for (u32 i = 0; i < kCount; ++i) make(kEditions[i], i);
    SW(var::CarTypeInfoArray, kCars);
    g_added = true;
}

const Edition *edition_of_ride(u32 type, u32 paint)
{
    if (!g_added || !paint) return nullptr;
    for (const Edition &e : kEditions)
        if (e.base == type && has_paint(e, paint)) return &e;
    return nullptr;
}

void edition_paint(u32 type, u32 paint)
{
    const Edition *e = edition(type);
    if (!e || has_paint(*e, paint)) return;
    const u32 car = line_of(*e), count = LB(car + kPaintCount);
    if (count >= kPaintsMost) return;
    SB(car + kPaints + count, static_cast<u8>(paint));
    SB(car + kPaintCount, static_cast<u8>(count + 1));
    if (!count) SW(car + kPaintDefault, paint);
}

bool build_edition_ride(u32 ride, u32 type, u32 paint)
{
    const Edition *e = edition(type);
    if (!e) return false;
    memset(host(ride), 0, kRideBytes);
    SW(ride, e->base);
    SB(ride + kRidePaint, static_cast<u8>(has_paint(*e, paint) ? paint : paint_of(*e)));
    return true;
}

} // namespace game

using namespace game;

u32 pc_car_types() { return g_added ? kDiscCars + kCount : kDiscCars; }

void HOOK_GetAccelerationTable__F7CarType(Ctx &c, void (*orig)(Ctx &))
{
    const Edition *e = edition(c.r[4].w[0]);
    if (!e) return orig(c);
    c.r[2].d[0] = static_cast<s32>(kSpeeds + (e->type - kDiscCars) * kSpeedsBytes + kSpeedsTable);
}

// how the radio and the announcer call a car
void HOOK_ConvertCarTypeToDescription__6Speechi(Ctx &c, void (*orig)(Ctx &))
{
    if (const Edition *e = edition(c.r[4].w[0])) c.r[4].d[0] = e->base;
    orig(c);
}

void HOOK_GetSelectedRideInfo__18FrontendPlayerInfo9GameTypes(Ctx &c, void (*orig)(Ctx &))
{
    const u32 player = (c.r[4].w[0] - (var::Fred + kFredPlayers)) / kFredPlayerBytes, mode = c.r[5].w[0];
    orig(c);
    const u32 ride = c.r[2].w[0];
    const Edition *e = player < 2 && mode < kModes ? edition_of_ride(LW(ride), LB(ride + kRidePaint)) : nullptr;
    if (!e) return;
    const u32 ours = kRides + (player * kModes + mode) * kRideBytes;
    memcpy(host(ours), host(ride), kRideBytes);
    SW(ours, e->type);
    c.r[2].d[0] = static_cast<s32>(ours);
}

void HOOK_DoSnapshot__8RideInfoP14ReplaySnapshot(Ctx &c, void (*orig)(Ctx &))
{
    const u32 ride = c.r[4].w[0];
    if (const Edition *e = edition(LW(ride))) SW(ride, e->base);
    orig(c);
    if (const Edition *e = edition_of_ride(LW(ride), LB(ride + kRidePaint))) SW(ride, e->type);
}

void HOOK___13VisibleCarSetP18FrontendPlayerInfob(Ctx &c, void (*orig)(Ctx &))
{
    const u32 list = c.r[4].w[0], player = c.r[5].w[0], cop = c.r[6].w[0] & 0xff;
    orig(c);
    if (!g_added || !g_cfg.alpha_cars || cop) return;
    g_pc_ctx = &c;
    if (!call(fn::IsEventGame, {var::Fred})) add_to_list(list, player);
}

// The game hides every car's icon first, of its 64; the two have theirs on the screens as well.
void HOOK_SetupThumbnails__11CarSelector(Ctx &c, void (*orig)(Ctx &))
{
    const u32 screen = LW(c.r[4].w[0] + kSelectorScreen);
    orig(c);
    g_pc_ctx = &c;
    for (const Edition &e : kEditions) call(fn::FlailerSetVisibility, {screen, pc_hash((std::string("THUMBNAIL_") + e.name).c_str()), 0});
}

void HOOK_MaybeRecordHighScore__14HighScoreTableP4RaceP9RacingCar(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    if (!lan_record_counts()) return;
    orig(c);
    keep_records();
}

void HOOK___12BestLapTimesi(Ctx &c, void (*orig)(Ctx &)) { show_records(c, orig); }
void HOOK___14BestTotalTimesi(Ctx &c, void (*orig)(Ctx &)) { show_records(c, orig); }
