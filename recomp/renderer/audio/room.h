// Makes the sound of a room: reflections that lose their high notes, four echoes and two smearing stages. It works at half the mix's
// rate or so (24 kHz), as the game's did.
#pragma once
#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "audio/glide.h"
#include "audio/reverb.h"

namespace audio {

class Room {
public:
    explicit Room(int rate);                            // Hz, of the mix
    void set(const Reverb &wanted, int over_frames);

    // Adds the room's answer to `left_in` and `right_in` to the mix. No memory is taken.
    void add(std::span<const float> left_in, std::span<const float> right_in, std::span<float> left, std::span<float> right);

private:
    struct Shape {                                      // places in the memory, counted from the running one
        std::array<std::size_t, 2> same = {}, same_before = {}, same_from = {}, cross = {}, cross_before = {}, cross_from = {};
        std::array<std::array<std::size_t, 2>, 4> echo = {};
        std::array<std::array<std::size_t, 2>, 2> smear = {}, smear_from = {};
        std::array<float, 4> echo_gain = {};
        std::array<float, 2> smear_gain = {};
        float softness = 0, wall = 0;
    };
    void take_wanted();
    void step(const std::array<float, 2> &in, std::array<float, 2> &out);
    float &at(std::size_t place);

    std::vector<float> memory_;
    std::size_t running_ = 0;
    Shape shape_;
    double scale_ = 1;                                  // of the places: the rate it works at over 24 kHz
    int divide_ = 2;                                    // mixed samples a step
    Reverb now_, wanted_;
    int swap_frames_ = 0;
    Glide volume_, gate_{1};
    int phase_ = 0;
    std::array<float, 2> sum_ = {}, before_ = {}, latest_ = {};
};

} // namespace audio
