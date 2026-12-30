// Extras, Extra Cars & Liveries: fourteen paints of the build A0.98 (7 March 2002) that the released game lost or changed, as further squares in
// the car selection of eleven cars. Three more are the paints of the two cars the released game lost (alpha_editions.cpp).
//
// The game knows a paint by the car and a number: a line of its table (SkinInfo: the light it takes, the square), and two pictures by name,
// <car>_SKIN<number> and <car>_SKIN<number>B. The alpha's have numbers of their own from 60 on. Their lines and their pictures are given to the
// game as it reads the disc's table, always: a replay or a save with such a paint is drawn right whatever the row says. The pictures are a
// pack of ours beside the disc's, there all the time, so the game's loader of paints finds nothing to read for them and goes on.
//
// The row says only whether the player may choose them. What there is to choose is CarStatus's list, made again each time a mode is
// entered, so the row counts from the next car selection on. Opponents, traffic, police and the disc's demos pick from the car's own record
// (CarTypeInfo) and never get these. With the row off a car that was left in one of them has the disc's nearest paint again.
//
// The disc's longest list has eight paints, and the half of the screen each of two players has is as high as eight squares: with more of them
// (the 911 Turbo and the M5 have nine now) the lowest ones and the arrow under them would be past the lower half's edge. There the squares
// are smaller, so that the column is as high as eight.
#include "game/alpha_editions.h"
#include "game/flat.h"

#include <string>
#include <vector>

#include "host.h"

namespace game {
namespace {

constexpr u32 kCarTable = 0x34600, kPaintTable = 0x34601;                                           // the chunks with the disc's cars and paints
constexpr u32 kPaintBytes = 64, kPaintNumber = 4, kPaintNearest = 52;                               // SkinInfo; its first padding word is ours
constexpr u32 kInfoBytes = 164, kInfoHash = 32;                                                     // TextureInfo
constexpr u32 kTypeModel = 32;                                                                      // CarTypeInfo::BaseModelName
constexpr u32 kListPaints = 4, kListCount = 16, kListMost = 10;                                     // CarStatus
constexpr u32 kPlayers = 0x10738, kPlayerBytes = 1744, kRides = 0x674, kRideBytes = 8, kRideNumber = 5, kModes = 11;        // Fred

// the column of squares: CarSelector, the two halves of the two players' screen, the game's places in them (UpdateSwatches, 0x195d78)
constexpr u32 kSelectorScreen = 32, kSelectorSquares = 232, kSelectorNames = 236;
constexpr u32 kHalves[] = {0x18dc8e52, 0x18dc8e53}, kFrame = 0x7fe46db3, kDownArrow = 0x20d73d01;
constexpr int kColumnX = 606, kColumnY[] = {77, 321}, kStep = 18, kSquare = 16, kFits = 8, kFrameOut = 4;

// in our memory: the pack and its name, the table of paints, then the records of pictures and their bytes
constexpr u32 kPack = EXT_BASE + kAlphaCarsOff, kPackName = kPack + 0x100, kTable = kPack + 0x200, kInfos = kPack + 0x10000;
constexpr u32 kTableMost = (kInfos - kTable) / kPaintBytes, kEnd = kPack + kAlphaPaintsRoom;

struct Paint {
    u32 type = 0, number = 0, nearest = 0;
};
std::vector<Paint> g_paints;                    // those the game has

struct File {
    const u8 *paints = nullptr, *infos = nullptr, *bytes = nullptr;
    u32 paint_count = 0, info_count = 0, byte_count = 0;
};

u32 word(const u8 *p)
{
    u32 v;
    memcpy(&v, p, 4);
    return v;
}

bool read_file(File &f)
{
    const u8 *carried = nullptr;
    std::size_t bytes = 0;
    if (!host_resource("ALPHA_CARS", carried, bytes) || bytes < 16 || memcmp(carried, "ALPC", 4)) return false;
    f.paint_count = word(carried + 4), f.info_count = word(carried + 8), f.byte_count = word(carried + 12);
    if (f.paint_count > 100 || f.info_count > 1000 || f.info_count < 2 * f.paint_count) return false;
    const u32 infos = 16 + f.paint_count * kPaintBytes, data = (infos + f.info_count * kInfoBytes + 127) & ~127u;
    if (data + static_cast<std::size_t>(f.byte_count) != bytes) return false;
    f.paints = carried + 16, f.infos = carried + infos, f.bytes = carried + data;
    return true;
}

// The pictures, once, for good: a TexturePack made as LoaderTexturePack (0x100820) makes one, but in our memory and not in the game's heap,
// which stays as it was.
bool pictures_ready(const File &f)
{
    static int state;
    if (state) return state > 0;
    state = -1;
    const u32 data = (kInfos + f.info_count * kInfoBytes + 127) & ~127u;
    if (data + f.byte_count > kEnd || !ext_commit(kAlphaCarsOff, kAlphaCarsRoom)) return false;
    memset(host(kPack), 0, kInfos - kPack);
    memcpy(host(kInfos), f.infos, f.info_count * kInfoBytes);
    memcpy(host(data), f.bytes, f.byte_count);
    memcpy(host(kPackName), "AlphaCars", 10);
    call(fn::MakeTexturePack, {kPack, kPackName, 0});
    call(fn::AttachTextureTable, {kPack, kInfos, f.info_count});
    call(fn::AssignTextureData, {kPack, data, 0, f.byte_count});
    state = 1;
    return true;
}

bool there(u32 table, u32 count, u32 type, u32 number)
{
    for (u32 i = 0; i < count; ++i)
        if (LW(table + i * kPaintBytes) == type && LW(table + i * kPaintBytes + kPaintNumber) == number) return true;
    return false;
}

u32 name_hash(const std::string &name)          // bStringHash (0x2534a8)
{
    u32 h = 0xffffffff;
    for (const char letter : name) h = h * 33 + static_cast<u8>(letter);
    return h;
}

// The game has its table of paints from here on with ours after the disc's.
void add_paints()
{
    g_paints.clear();
    const u32 table = LW(var::SkinInfoTable), count = LW(var::NumSkinInfo), types = LW(var::CarTypeInfoArray);
    File f;
    if (!table || !count || !types) return;
    if (!read_file(f) || count + f.paint_count > kTableMost || !pictures_ready(f)) {
        fprintf(stderr, "alpha cars: the paints in the exe cannot be given to the game\n");
        return;
    }
    memcpy(host(kTable), host(table), count * kPaintBytes);
    u32 now = count;
    for (u32 i = 0; i < f.paint_count; ++i) {
        const u8 *paint = f.paints + i * kPaintBytes;
        const Paint p{word(paint), word(paint + kPaintNumber), word(paint + kPaintNearest)};
        if (p.type >= pc_car_types() || there(table, count, p.type, p.number)) continue;
        // a disc with another table of cars: only what still is that car, by the name its picture will be asked for under
        const char *model = reinterpret_cast<const char *>(host(types + p.type * kCarBytes + kTypeModel));
        if (name_hash(std::string(model, strnlen(model, 32)) + "_SKIN" + std::to_string(p.number)) != word(f.infos + 2 * i * kInfoBytes + kInfoHash)) continue;
        memcpy(host(kTable + now++ * kPaintBytes), paint, kPaintBytes);
        g_paints.push_back(p);
        edition_paint(p.type, p.number);
    }
    SW(var::SkinInfoTable, kTable);
    SW(var::NumSkinInfo, now);
    fprintf(stderr, "alpha cars: %u paints after the disc's %u\n", now - count, count);
}

// The row is off: a ride of either player's, in any mode, that was left in this car's alpha paint has the disc's nearest. So does one that
// stands for its NFS Edition: it is the ordinary car again.
void put_back(u32 type)
{
    for (u32 player = 0; player < 2; ++player)
        for (u32 mode = 0; mode < kModes; ++mode) {
            const u32 ride = var::Fred + kPlayers + player * kPlayerBytes + kRides + mode * kRideBytes;
            if (LW(ride) != type) continue;
            const Edition *e = edition_of_ride(type, LB(ride + kRideNumber));
            for (const Paint &p : g_paints)
                if (p.type == (e ? e->type : type) && p.number == LB(ride + kRideNumber)) {
                    SB(ride + kRideNumber, static_cast<u8>(p.nearest));
                    break;
                }
        }
}

void place(u32 screen, u32 object, float size, int x, int y)
{
    Ctx &c = *g_pc_ctx;
    const Ctx saved = c;
    for (const u32 scale : {fn::FlailerSetScaleX, fn::FlailerSetScaleY}) {
        c.r[4].d[0] = static_cast<s32>(screen), c.r[5].d[0] = static_cast<s32>(object);
        c.f[12].f = size;
        c.r[29].d[0] = saved.r[29].d[0] - 0x200;
        ps2_call(c, scale);
        c = saved;
    }
    call(fn::FlailerSetTopLeftPosition, {screen, object, static_cast<u32>(x), static_cast<u32>(y)});
}

// The game has just put the squares, the frame round the chosen one and the arrow in their places.
void squares_in_their_half(u32 selector)
{
    static bool smaller[2];                             // that half's objects have been made smaller
    const u32 screen = LW(selector + kSelectorScreen);
    const int half = screen == kHalves[0] ? 0 : screen == kHalves[1] ? 1 : -1, count = static_cast<int>(LW(selector + kSelectorSquares));
    if (half < 0 || count <= 0 || count > static_cast<int>(kListMost) || (count <= kFits && !smaller[half])) return;
    smaller[half] = count > kFits;
    const int step = count > kFits ? kFits * kStep / count : kStep;
    const float size = static_cast<float>(step) / kStep;
    const auto shown = [size](int n) { return static_cast<int>(static_cast<float>(n) * size + 0.5f); };
    const int in = (kSquare - shown(kSquare)) / 2, chosen = (static_cast<int>(call(fn::FlailerGetTopLeftY, {screen, kFrame})) + kFrameOut - kColumnY[half]) / kStep;
    for (int i = 0; i < count; ++i) place(screen, LW(selector + kSelectorNames + static_cast<u32>(i) * 4), size, kColumnX + in, kColumnY[half] + i * step);
    place(screen, kFrame, size, kColumnX + in - shown(kFrameOut), kColumnY[half] + chosen * step - shown(kFrameOut));
    call(fn::FlailerSetTopLeftPosition, {screen, kDownArrow, static_cast<u32>(kColumnX), static_cast<u32>(kColumnY[half] + count * step + 2)});
}

} // namespace
} // namespace game

using namespace game;

void HOOK_LoaderCarInfo__FP6bChunk(Ctx &c, void (*orig)(Ctx &))
{
    const u32 chunk = c.r[4].w[0];
    orig(c);
    const u32 kind = chunk ? LW(chunk) : 0;
    if (kind != kCarTable && kind != kPaintTable) return;
    g_pc_ctx = &c;
    if (kind == kCarTable) {
        add_editions();
        return;
    }
    add_paints();
    paint_squares_alike();
}

// the i-th of the alpha's paints of one of the disc's cars, its number; 0: no more (lan_choice.cpp: a LAN race's cars)
u32 pc_extra_paint(u32 type, u32 i)
{
    for (const Paint &p : g_paints)
        if (p.type == type && type < kDiscCars && !i--) return p.number;
    return 0;
}

// CarStatus::AddAllSkins(CarTypeInfo *): every paint of a car, for a player to choose from
void HOOK_AddAllSkins__9CarStatusP11CarTypeInfo(Ctx &c, void (*orig)(Ctx &))
{
    const u32 list = c.r[4].w[0], types = LW(var::CarTypeInfoArray), type = (c.r[5].w[0] - types) / kCarBytes;
    orig(c);
    if (!types || type >= kDiscCars) return;
    if (!g_cfg.alpha_cars) {
        put_back(type);
        return;
    }
    for (const Paint &p : g_paints) {
        const u32 count = LW(list + kListCount);
        if (p.type != type || !count || count >= kListMost) continue;
        SB(list + kListPaints + count, static_cast<u8>(p.number));
        SW(list + kListCount, count + 1);
    }
}

void HOOK_UpdateSwatches__11CarSelector(Ctx &c, void (*orig)(Ctx &))
{
    const u32 selector = c.r[4].w[0];
    orig(c);
    g_pc_ctx = &c;
    squares_in_their_half(selector);
}
