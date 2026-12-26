// Whose finish starts the others' time to finish (lan_results.cpp). A player's own, as its game says it: a car that the computer drives,
// for a player who left or is not heard for a while, is over the line in each game at another time, and first perhaps in one only.
#pragma once
#include <cstdint>

#include "lan_kinds.h"

// said: by the slots, n of them, a player's own game says that they are over the line; me: ours. -1: nobody yet
inline int first_over(const bool *said, int n, int me)
{
    for (int s = 0; s < n; s++) if (s != me && said[s]) return s;
    return me >= 0 && me < n && said[me] ? me : -1;
}

// The place in the words on the finish line, the one the results will have: among the players over the line, by their own times. The cars of who
// left, which may be home long before, and who is out are behind them all. fins: each slot's finish by its own game (lan_kinds.h), ours: our own
inline int finish_place(const uint32_t *fins, int n, int me, uint32_t ours)
{
    int place = 1;
    for (int s = 0; s < n; s++) if (s != me && lan_home(fins[s]) && fins[s] < ours) place++;
    return place;
}
