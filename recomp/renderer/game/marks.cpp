// The game keeps tyre marks in sets of up to eight points (SkidSet), the sets in cells of 64 m (Clan), and draws a set by its middle's
// distance, whole or not at all, in six steps; the last is 62 m away behind the car with a wide view. It has room for 128 sets of all
// the cars together: a new one past them takes the place of the one not drawn for longest.
// Here, at Level of Detail Maximum, each point fades by its own distance (app/tyre_marks.h) and 1024 sets are kept.
#include "game/marks.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "app/tyre_marks.h"
#include "core/log.h"
#include "game/alpha_cameras.h"
#include "game/effects.h"

namespace game {
namespace {

// bWare's SlotPool: the slots follow it, the free ones each with the next one's address
constexpr u32 kPoolFree = 16, kPoolUsed = 24, kPoolMostUsed = 28, kPoolSlots = 36, kPoolTotal = 44, kPoolHead = 48;
constexpr u32 kSetBytes = 272, kMostSets = 1024;
constexpr u32 kNodeBytes = 12, kMoreNodes = 896;        // a set hangs in its cell's list by a node, and the nodes have a pool of their own
// Past the PS2's 32 MB, and past what the port has there (ps2.h's list): the game's heap stays laid out as it was.
constexpr u32 kPoolOff = 202u << 20, kPool = EXT_BASE + kPoolOff, kPoolBytes = kPoolHead + kMostSets * kSetBytes;
constexpr u32 kNodes = kPool + kPoolBytes, kRoomBytes = kPoolBytes + kMoreNodes * kNodeBytes;
static_assert(kPoolOff + kRoomBytes <= kDriverClipsOff, "the tyre marks run into the driver's gestures");

u32 g_games_pool = 0;                                   // the game's own of 128, unused while this one stands in for it

// The list nodes' pool is made once, at the program's start, and grows in the middle of the game's heap when it is empty. So it gets
// more for the marks from here, behind its own: what the game takes without them stays where it was.
bool more_nodes()
{
    const u32 pool = LW(var::bPNodeSlotPool);
    if (!pool) return false;
    for (u32 i = 0; i < kMoreNodes; ++i) SW(kNodes + i * kNodeBytes, i + 1 < kMoreNodes ? kNodes + (i + 1) * kNodeBytes : 0);
    u32 last = pool + kPoolFree;
    while (LW(last)) last = LW(last);
    SW(last, kNodes);
    SW(pool + kPoolTotal, LW(pool + kPoolTotal) + kMoreNodes);
    return true;
}

void room_for_marks()                                   // the game has just made its pool: no set lives yet
{
    static const bool ready = ext_commit(kPoolOff, kRoomBytes) && more_nodes();
    const u32 games = LW(var::SkidSetSlotPool);
    if (!ready || !games || games == kPool || LW(games + kPoolUsed)) return;
    memcpy(host(kPool), host(games), kPoolHead);        // its name, flags and the size of a slot
    for (u32 i = 0; i < kMostSets; ++i) SW(kPool + kPoolHead + i * kSetBytes, i + 1 < kMostSets ? kPool + kPoolHead + (i + 1) * kSetBytes : 0);
    SW(kPool + kPoolFree, kPool + kPoolHead);
    SW(kPool + kPoolUsed, 0), SW(kPool + kPoolMostUsed, 0);
    SW(kPool + kPoolSlots, kMostSets);
    g_games_pool = games;
    SW(var::SkidSetSlotPool, kPool);
    marks_begin();
}

void to_front(u32 node, u32 list)                       // a bNode of a list becomes its first
{
    const u32 next = LW(node), previous = LW(node + 4);
    SW(previous, next), SW(next + 4, previous);
    const u32 first = LW(list);
    SW(list, node), SW(first + 4, node);
    SW(node, first), SW(node + 4, list);
}

struct Eye {
    u32 world_to_clip;
    int view_id;
    core::Vec3 at;
    float view_h, reach;
};
struct Counts {
    int frames = 0;
    u32 drawn = 0;
};
Counts g_counts;
std::vector<std::pair<u32, u32>> g_in_view;             // a mark's picture, its SkidSet
std::vector<Corner> g_corners;                          // of the marks of one picture

bool box_in_view(u32 low, u32 high, const Eye &eye) { return call(fn::IsBoundingBoxVisible, {low, high, eye.world_to_clip}) != 0; }

void look_at(u32 set, const Eye &eye)
{
    const core::Vec3 low = read_vec3(set + 96), high = read_vec3(set + 80);
    const core::Vec3 nearest{std::clamp(eye.at.x, low.x, high.x), std::clamp(eye.at.y, low.y, high.y), std::clamp(eye.at.z, low.z, high.z)};
    if (core::length(nearest - eye.at) >= eye.reach) return;
    if (const u32 car = LW(set + 36); car && !(LW(car + 1300) >> eye.view_id & 1)) return;        // not in this player's view
    if (!box_in_view(set + 96, set + 80, eye)) return;
    to_front(set, var::SkidSetList);
    ++g_counts.drawn;
    if (const u32 picture = LW(var::SkidTextureInfo + LW(set + 56) * 4)) g_in_view.emplace_back(picture, set);
}

void draw_set(u32 set, const Eye &eye)
{
    struct Point {
        core::Vec3 left, right;
        u32 colour;
    };
    auto point = [&](u32 n) {
        const u32 at = set + 112 + n * 16;
        const core::Vec3 middle = read_vec3(at) + core::Vec3{0, 0, 0.05f};
        const core::Vec3 half = core::Vec3{static_cast<float>(static_cast<s8>(LB(at + 12))), static_cast<float>(static_cast<s8>(LB(at + 13))),
                                           static_cast<float>(static_cast<s8>(LB(at + 14)))} * (1.0f / 64);
        const float seen = app::mark_seen(static_cast<float>(LB(at + 15)) / 255, core::length(middle - eye.at), eye.view_h);
        return Point{middle + half, middle - half, 0x808080u | static_cast<u32>(seen * 127.5f) << 24};
    };
    const u32 count = std::min<u32>(LW(set + 240), 8);
    if (count < 2) return;
    Point from = point(0);
    for (u32 n = 1; n < count; ++n) {
        const Point to = point(n);
        if ((from.colour | to.colour) >> 24)
            g_corners.insert(g_corners.end(), {{from.left, from.colour, {0, 0}}, {to.left, to.colour, {1, 0}}, {from.right, from.colour, {0, 1}}, {to.right, to.colour, {1, 1}}});
        from = to;
    }
}

} // namespace

void marks_begin()
{
    if (!g_games_pool) return;
    const u32 most = g_cfg.max_detail ? kMostSets : LW(g_games_pool + kPoolTotal);
    while (LW(kPool + kPoolUsed) > most) {              // the setting has just been changed: those not drawn for longest go
        const u32 last = LW(var::SkidSetList + 4);
        if (last == var::SkidSetList) break;
        call(fn::DeleteThisSkid, {last});
    }
    SW(kPool + kPoolTotal, most);                       // "full" is as many in use as this, and then the game itself makes room

    if (++g_counts.frames >= 600) {
        core::log_info("tyre marks: {} sets kept of {}, {} drawn a step", LW(kPool + kPoolUsed), most, g_counts.drawn / static_cast<u32>(g_counts.frames));
        g_counts = {};
    }
}

void marks_draw(u32 world_to_clip, u32 view)
{
    if (!g_cfg.max_detail) {
        call(fn::RenderClans, {world_to_clip, view});
        return;
    }
    Eye eye{world_to_clip, static_cast<int>(LW(view)), read_vec3(LW(view + 56) + 64), read_float(view + 8), 0};
    eye.reach = app::marks_reach(eye.view_h);
    const bool a_scene_plays = LB(view + 6) != 0;
    const u32 now = LW(var::WorldTime);
    for (u32 cell = LW(var::ClanList), next; cell != var::ClanList; cell = next) {
        next = LW(cell);
        if (!box_in_view(cell + 48, cell + 64, eye)) continue;
        if (static_cast<s32>(now - LW(cell + 20)) >= 301) SW(cell + 20, now), to_front(cell, var::ClanList);        // the game's: a cell in view is not the next to go
        if (a_scene_plays) continue;
        for (u32 node = LW(cell + 8); node != cell + 8; node = LW(node)) look_at(LW(node + 8), eye);
    }
    // by pictures, one draw each; what is of one picture stays in the game's order
    std::stable_sort(g_in_view.begin(), g_in_view.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (std::size_t i = 0; i < g_in_view.size(); ++i) {
        draw_set(g_in_view[i].second, eye);
        if (i + 1 < g_in_view.size() && g_in_view[i + 1].first == g_in_view[i].first) continue;
        effects_pieces(g_in_view[i].first, g_corners);
        g_corners.clear();
    }
    g_in_view.clear();
}

} // namespace game

using namespace game;

void HOOK_InitSkids__Fv(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    room_for_marks();
}

void HOOK_CloseSkids__Fv(Ctx &c, void (*orig)(Ctx &))
{
    if (g_games_pool) SW(var::SkidSetSlotPool, g_games_pool), g_games_pool = 0;                 // no set lives any more: CloseClans came before
    orig(c);
}
