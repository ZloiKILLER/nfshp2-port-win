// How many things can lie knocked over at once, and what becomes of the next one a car touches (issue 95 of the release repository).
//
// A cactus, a sign or a barrel is a piece of the scenery until something touches it. The game then takes it out of the scenery and puts a
// body that falls and rolls in its place (a Smokeable), and it has 32 of those. With all 32 in use it took the touched thing away all the
// same: nothing fell, and the place stayed empty to the end of the race. The petrol station of the desert has 53 such things within 120 m,
// and a body is free again only 45 s after its fall and 120 m away from the players.
//
// Here, at Level of Detail Maximum, a race has 96 bodies, and a thing there is no body for stays where it stands. What is counted for the
// bodies grows with them: their share of the physics, the pieces of road and ground under them, the numbers all colliding things go by, and
// the room in a replay's snapshot. What does not grow is the table a step gathers the moving ones in: a thing that would break into more
// than it holds stays whole.
//
// At Level of Detail Original, and in the demos on the disc, which are recordings of the PS2, the game keeps its own sizes, and the touched
// thing goes. A race keeps what it was loaded with: the row switched on the way counts from the next loading of a track.
#include "game/knock_over.h"

#include <algorithm>
#include <bitset>

#include "game/game.h"
#include "pcconfig.h"
#include "pcheap.h"

namespace game {
namespace {

constexpr u32 kDemoFlag = 28;                           // RaceParameters::ReplayDemoMode
constexpr u32 kPoolUsed = 24;                           // SlotPool::NumAllocatedSlots

constexpr u32 kBodies = 96, kGamesBodies = 32;
constexpr u32 kGround = 256, kGamesGround = 160;        // the ground is a colliding thing too, piece by piece, while something is near it
// The road's pieces in use: each car, camera and moving thing holds those round it. With none left and all of them held the game stops for
// good. In the densest places 96 things on the move hold up to 1400, and 14 cars 700 more.
constexpr u32 kRoad = 3072, kGamesRoad = 1024;
struct Larger {
    const char *pool;
    u32 more;
};
constexpr Larger kLarger[] = {
    {"SmokeableSlotPool", kBodies - kGamesBodies},
    {"RigidBodySlotPool", kBodies - kGamesBodies},
    {"TrackPolygonCollisionBodySlotPool", kGround - kGamesGround},
    {"TrackPolygonSlotPool", kRoad - kGamesRoad},
};

// Every colliding thing but a standing one has a number. The game has 206, for 14 cars, 160 pieces of ground and 32 bodies, and does not look
// whether one is left. 512 leave some for smoke bombs, spikes, rockets and what a breaking thing falls into. A multiple of 8: it keeps their
// bits in number / 8 bytes, rounded down.
constexpr u32 kNumbers = 512;
constexpr u32 kGamesRow = 206;                          // a pair's bit in the game's field: a row for the first, a column for the second
constexpr u32 kGamesField = (kNumbers * kGamesRow + kNumbers) / 8;
constexpr u32 kFirstBody = 96, kSecondBody = 100, kNumber = 14;      // CollisionBodyWitness::pBody1, pBody2, CollisionBody::ID

// A thing that breaks leaves up to four in its place, and the game does not ask whether there is room for them. World::DoTimestepMove has a
// table of 174 for all that moves: 14 cars, 25 of the helicopter's bombs, spikes and rockets, 10 barrels of a road block, and these. (No thing
// on the disc breaks; a mod's can.)
constexpr u32 kPieces = 24;
constexpr u32 kKind = 272, kKindPieces = 124;           // Smokeable::SI, SmokeableInfo::NumChildren

// A replay starts from a snapshot of the race, which holds 118 bytes for a moving body. The fullest one the developers recorded is 32.5 KB of
// 37; with 64 bodies more, their ground and their touching it can be 53, and the times and events of a long race are up to 20 on top.
constexpr u32 kSnapshotHead = 344, kSnapshotRoom = 96 << 10, kGamesRoom = 37888;
constexpr u32 kSnapshotAt = 336, kSnapshotFull = 65;    // ReplaySnapshot::DataPosition, OverflowedFlag

bool g_more = false;                                    // the track was loaded for a race at Level of Detail Maximum
SnapshotUse g_snapshots;
std::bitset<kNumbers * kNumbers> g_pairs;               // which two are watched for touching, by their numbers

int number_of(u32 body) { return static_cast<s16>(LH(body + kNumber)); }

void watch(int one, int other, bool on)
{
    if (one < 0 || other < 0) return;
    g_pairs[static_cast<size_t>(one) * kNumbers + static_cast<size_t>(other)] = on;
    g_pairs[static_cast<size_t>(other) * kNumbers + static_cast<size_t>(one)] = on;
}

void larger_block(u32 pointer, u32 bytes)               // a zeroed block of the game's own, larger, in place of the one just made
{
    call(fn::bFree, {LW(pointer)});
    const u32 block = call(fn::bMalloc, {bytes, 0});
    memset(host(block), 0, bytes);
    SW(pointer, block);
}

// The game asks for a snapshot's block in four places, each time by the PS2's size and this name.
u32 larger_snapshot(u32 bytes, const char *name)
{
    return bytes == kSnapshotHead + kGamesRoom && !strcmp(name, "ReplaySnapshot") ? kSnapshotHead + kSnapshotRoom : 0;
}

// What a snapshot can hold goes by the block it really has.
u32 room_of(u32 snapshot)
{
    const u32 block = heap_block_room(snapshot);
    return block >= kSnapshotHead + kSnapshotRoom ? kSnapshotRoom : kGamesRoom;
}

} // namespace

SnapshotUse snapshot_use() { return g_snapshots; }

} // namespace game

using namespace game;

// The first of the track's makers that matters here: what the others make goes by g_more too.
void HOOK_InitCollisionBody__Fv(Ctx &c, void (*orig)(Ctx &))
{
    g_more = g_cfg.max_detail && !LW(var::TheRaceParameters + kDemoFlag);
    g_heap_larger = g_more ? larger_snapshot : nullptr;
    orig(c);
    if (!g_more) return;
    call(fn::SetMaxNumbers, {LW(var::pCollisionBodyNumberAllocator), kNumbers});
    larger_block(var::pCollisionBodyTable, kNumbers * 4);
    larger_block(var::pWitnessExistanceBitField, kGamesField);
    g_pairs.reset();
}

void HOOK_bNewSlotPool__FiiPCci(Ctx &c, void (*orig)(Ctx &))
{
    if (g_more && c.r[6].w[0])
        for (const Larger &l : kLarger)
            if (!strcmp(reinterpret_cast<const char *>(host(c.r[6].w[0])), l.pool)) c.r[5].d[0] = c.r[5].w[0] + l.more;
    orig(c);
}

// The game deletes the standing thing whether or not a body has come of it, and goes on without it when it is told there is none.
void HOOK_ConvertToSmokeable__FP13CollisionBody(Ctx &c, void (*orig)(Ctx &))
{
    if (g_more && LW(LW(var::SmokeableSlotPool) + kPoolUsed) >= kBodies) c.r[2].d[0] = 0;
    else orig(c);
}

// Told that nothing has come of it, the game goes on with the thing as it is; the next blow tries again.
void HOOK_Break__9SmokeablePP20DynamicCollisionBody(Ctx &c, void (*orig)(Ctx &))
{
    const u32 pieces = LW(LW(c.r[4].w[0] + kKind) + kKindPieces);
    if (g_more && LW(LW(var::SmokeableSlotPool) + kPoolUsed) + pieces > kBodies + kPieces + 1) c.r[2].d[0] = 0;
    else orig(c);
}

// The pairs: the game's functions still write its own field, by rows of 206, where larger numbers would share bits. With g_more nobody reads it.
void HOOK___20CollisionBodyWitnessP13CollisionBodyT1(Ctx &c, void (*orig)(Ctx &))
{
    const int one = number_of(c.r[5].w[0]), other = number_of(c.r[6].w[0]);
    orig(c);
    if (g_more) watch(one, other, true);
}

void HOOK_dtor__20CollisionBodyWitness(Ctx &c, void (*orig)(Ctx &))
{
    const u32 witness = c.r[4].w[0];
    if (g_more) watch(number_of(LW(witness + kFirstBody)), number_of(LW(witness + kSecondBody)), false);
    orig(c);
}

void HOOK_DoesWitnessExist__20CollisionBodyWitnessP13CollisionBodyT1(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_more) {
        orig(c);
        return;
    }
    const int one = number_of(c.r[4].w[0]), other = number_of(c.r[5].w[0]);
    c.r[2].d[0] = one >= 0 && other >= 0 && g_pairs[static_cast<size_t>(one) * kNumbers + static_cast<size_t>(other)];
}

// What is written past the game's own room in a snapshot. Past the block's room the game's code marks the snapshot as full, and drops it:
// at worst a replay is missing. Reading goes by what was written, and needs nothing here.
void HOOK_WriteData__14ReplaySnapshotPviii(Ctx &c, void (*orig)(Ctx &))
{
    const u32 snapshot = c.r[4].w[0], bytes = c.r[6].w[0], at = LW(snapshot + kSnapshotAt), end = at + bytes;
    const u32 room = g_more && end >= kGamesRoom ? room_of(snapshot) : kGamesRoom;
    if (end >= kGamesRoom && end < room) {
        memcpy(host(snapshot + kSnapshotHead + at), host(c.r[5].w[0]), bytes);
        SW(snapshot + kSnapshotAt, end);
    } else {
        const bool was_full = LB(snapshot + kSnapshotFull) != 0;
        orig(c);
        if (end >= room && !was_full) ++g_snapshots.dropped;
    }
    if (end < room && end > g_snapshots.longest) g_snapshots.longest = end;
    g_snapshots.room = std::max(g_snapshots.room, room);
}
