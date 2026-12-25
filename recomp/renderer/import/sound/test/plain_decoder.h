// The sound blocks read a second time in the plainest way, to check the importer against: written from the format's description, with
// doubles instead of shifts.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

struct PlainDecoder {
    double last = 0, last_but_one = 0;

    void block(std::span<const std::byte> file, std::size_t at, std::vector<std::int16_t> &out)
    {
        static const double first[] = {0, 60, 115, 98, 122}, second[] = {0, 0, 52, 55, 60};
        const int head = std::to_integer<int>(file[at]);
        const int range = head % 16 > 12 ? 9 : head % 16, filter = std::min(head / 16, 4);
        for (std::size_t i = 0; i < 28; ++i) {
            const int byte = std::to_integer<int>(file[at + 2 + i / 2]);
            int nibble = i % 2 ? byte / 16 : byte % 16;
            if (nibble >= 8) nibble -= 16;
            double value = std::floor(nibble * 4096.0 / std::pow(2.0, range));
            value += std::floor((last * first[filter] - last_but_one * second[filter] + 32.0) / 64.0);
            value = std::min(32767.0, std::max(-32768.0, value));
            last_but_one = last;
            last = value;
            out.push_back(static_cast<std::int16_t>(value));
        }
    }
};
