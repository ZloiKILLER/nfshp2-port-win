// How full the game's heap is, and its second part past the PS2's 32 MB (pcplatform.cpp).
#pragma once
#include "ps2.h"

struct HeapUse {
    u32 ps2_size, ps2_used, ps2_block;          // the PS2's part: all of it, what is taken, the largest free block
    u32 far_size, far_used, far_most;           // past 32 MB: all of it (0: there is none), what is taken, the most there was
    bool far_for_all;                           // hp2.ini's memory_128: whatever the PS2's part has no block for goes there
};
HeapUse pc_heap_use(u32 gp);

// The bytes a block of the game's heap has from p on, 0 if p is none.
u32 heap_block_room(u32 p);

// The guard: whether every block of the game's heap still has the header it was given, and every free piece its own. Something written past
// the end of its block spoils the next one's, and the game stops much later and somewhere else. Each spoiled one is told in the log once,
// with what lies before it. Returns how many are new. It only reads. settled: called by the game's own thread between two of its calls;
// false looks at the blocks alone, for the list of the free pieces may be in the middle of a change.
u32 pc_heap_guard(u32 gp, const char *when, bool settled = true);

// A thing that the port wants larger than the PS2 had it: the size, by the size and the name the game asks for, or 0. It lies past 32 MB;
// with no memory there it is as large as the game asked.
extern u32 (*g_heap_larger)(u32 bytes, const char *name);

// While one lives, what the game takes from its heap lies past 32 MB, whatever memory_128 says: for what the PS2 had no room for.
class HeapFar {
public:
    explicit HeapFar(bool wanted = true);
    ~HeapFar();
    HeapFar(const HeapFar &) = delete;
    HeapFar &operator=(const HeapFar &) = delete;

private:
    bool was_;
};
