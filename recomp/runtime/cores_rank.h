#pragma once
// The cores of an ARM phone split by kind (cores.cpp, Android): by each core's highest clock (cpufreq's cpuinfo_max_freq, kHz, by
// core number). The slowest clock's cores are the little ones, every other core fast: a big cluster and a prime core above it both
// are (the S20+'s 4 + 3 + 1). All at one clock: all fast, none slow. A core whose clock is not known (0) counts as fast.
#include <vector>

inline void cores_rank(const std::vector<unsigned> &max_khz, std::vector<int> &fast, std::vector<int> &slow)
{
    fast.clear(), slow.clear();
    unsigned low = 0, high = 0;
    for (unsigned k : max_khz)
        if (k) low = !low || k < low ? k : low, high = k > high ? k : high;
    for (int i = 0; i < (int)max_khz.size(); i++) (low < high && max_khz[i] == low ? slow : fast).push_back(i);
}
