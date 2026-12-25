// When what is drawn: steps come sixty a second, each when it is ready; the screen shows pictures at a rate of its own. Two clocks turn both
// into even motion. All times are seconds of one clock.
#pragma once
#include <algorithm>
#include <cmath>

namespace core {

// The time each step begins to be shown, and for how long it is. The steps are a step apart; the clock runs behind the latest of them by as much
// as they come unevenly, so that the next one is there when it is due.
class StepClock {
public:
    // usual: how long a step is meant to last. One that lasts longer (a processor that is too slow, a replay of a race that had such steps) is
    // taken for as long as they are on the whole, or its pictures would be over before the next step comes and the last of them stand still.
    double begin(double arrival, double usual)
    {
        measure(arrival, usual);
        const double wanted = arrival + kSpare;
        if (!running_ || std::abs(wanted - (begin_ + length_)) > kLost) begin_ = wanted, running_ = true;       // the first one, or after a stop
        else {
            begin_ += length_;
            const double late = wanted - begin_;
            begin_ += late * (late > 0 ? 0.1 : 0.01);
            if (length_ > usual) begin_ = std::min(begin_, wanted + length_);       // no longer in the queue than one step
        }
        return begin_;
    }
    double length() const { return length_; }       // of the step begin() was asked for last

private:
    void measure(double arrival, double usual)
    {
        const double apart = arrival - came_;
        if (came_ <= 0 || apart >= kStop || usual != usual_) apart_ = usual;
        else apart_ += (std::min(apart, 2 * apart_) - apart_) * 0.1;                // one long wait alone does not count for more than two
        came_ = arrival, usual_ = usual;
        length_ = apart_ > usual * kUneven ? apart_ : usual;
    }

    static constexpr double kSpare = 0.002, kLost = 0.05, kStop = 0.1;
    static constexpr double kUneven = 1.05;         // steps of the usual length come this unevenly; the clock makes up for so much by itself
    double begin_ = 0, length_ = 0;
    double came_ = 0, apart_ = 0, usual_ = 0;       // the last step: when it came, how far apart they are on the whole
    bool running_ = false;
};

// The time a picture shows. The pictures reach the screen evenly, though each is begun a little sooner or later: they are taken for as far
// apart as they are on the whole.
class PictureClock {
public:
    double next(double now)
    {
        if (last_ > 0) {
            const double apart = now - last_;
            apart_ = apart_ > 0 ? apart_ + (std::clamp(apart, apart_ * 0.5, apart_ * 1.5) - apart_) * 0.05 : apart;
        }
        last_ = now;
        shown_ += apart_;
        if (std::abs(now - shown_) > 2 * apart_) shown_ = now;                  // the first ones, or after a stop
        else shown_ += (now - shown_) * 0.1;
        return shown_;
    }

private:
    double last_ = 0, apart_ = 0, shown_ = 0;
};

} // namespace core
