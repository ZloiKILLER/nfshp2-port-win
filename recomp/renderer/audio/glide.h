// A value that moves evenly to where it is told to go, in samples of the mix.
#pragma once
#include <algorithm>

namespace audio {

class Glide {
public:
    explicit Glide(float value = 0) : now_(value), target_(value) {}

    void set(float target, int frames)
    {
        target_ = target;
        left_ = std::max(frames, 0);
        if (left_ == 0) now_ = target;
    }
    float advance(int frames)                           // the value after them
    {
        if (frames >= left_) {
            now_ = target_;
            left_ = 0;
        } else {
            now_ += (target_ - now_) * static_cast<float>(frames) / static_cast<float>(left_);
            left_ -= frames;
        }
        return now_;
    }
    float now() const { return now_; }
    float target() const { return target_; }

private:
    float now_, target_;
    int left_ = 0;
};

} // namespace audio
