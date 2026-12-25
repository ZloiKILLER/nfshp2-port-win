#include "app/picture_meter.h"

#include <algorithm>

namespace app {

bool PictureMeter::add(double now, double gpu_ms, double cpu_ms)
{
    if (began_ < 0) {
        began_ = last_ = now;
        return false;
    }
    longest_ = std::max(longest_, now - last_);
    last_ = now;
    ++pictures_;
    gpu_sum_ += gpu_ms;
    cpu_sum_ += cpu_ms;
    if (now - began_ < kOver) return false;
    rate_ = pictures_ / (now - began_);
    gpu_ms_ = gpu_sum_ / pictures_;
    cpu_ms_ = cpu_sum_ / pictures_;
    longest_ms_ = longest_ * 1000;
    began_ = now;
    gpu_sum_ = cpu_sum_ = longest_ = 0;
    pictures_ = 0;
    return true;
}

} // namespace app
