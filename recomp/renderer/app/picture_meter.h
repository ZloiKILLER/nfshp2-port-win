// Pictures a second and the card's time, as means over half a second: numbers that can be read.
#pragma once

namespace app {

class PictureMeter {
public:
    bool add(double now_seconds, double gpu_ms, double cpu_ms);         // one picture; true: the numbers below are new
    double pictures_a_second() const { return rate_; }
    double gpu_ms() const { return gpu_ms_; }
    double cpu_ms() const { return cpu_ms_; }
    double longest_ms() const { return longest_ms_; }                   // between two pictures

private:
    static constexpr double kOver = 0.5;
    double began_ = -1, last_ = -1;
    double gpu_sum_ = 0, cpu_sum_ = 0, longest_ = 0;
    int pictures_ = 0;
    double rate_ = 0, gpu_ms_ = 0, cpu_ms_ = 0, longest_ms_ = 0;
};

} // namespace app
