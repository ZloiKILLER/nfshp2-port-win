// The races' clocks (lan_cars.cpp). Every game counts the race's time by its own steps, so no two of them are quite alike: they start a moment apart,
// and a computer that cannot keep up falls behind. Each is held against this computer's clock (lan_now_ms), and by it against the other.
#pragma once
#include <algorithm>
#include <cmath>

// One race's clock, by readings of it. A reading may come late, by the network or a slow frame, and never early: of those of the last 0.4 s the least
// late one counts. (A shorter time would take a slow network for a slow clock, a longer one would follow a game that falls behind too late.)
class RaceClock {
public:
    // it was `race` at the moment `here` of this computer's clock, ms. One no newer than the newest was long on its way: not counted
    void heard(double race, double here)
    {
        if (count_ && race <= newest_) return;
        newest_ = race;
        lead_[count_ % kKept] = race - here, at_[count_ % kKept] = here, ++count_;
        ahead_ = race - here;
        for (unsigned i = 0; i < std::min(count_, kKept); ++i)
            if (here - at_[i] <= 400) ahead_ = std::max(ahead_, lead_[i]);
    }
    bool known() const { return count_ > 0; }
    double ahead() const { return ahead_; }     // of this computer's clock, ms

private:
    static constexpr unsigned kKept = 32;
    double lead_[kKept] = {}, at_[kKept] = {}, newest_ = 0, ahead_ = 0;
    unsigned count_ = 0;
};

// Another player's clock against ours, as their cars are shown by it. The cars go as fast as it does, so it is brought to what the two clocks say
// smoothly: what is missing in half a second, and that speed itself eased. More than a quarter of a second (a pause) at once.
class TheirTime {
public:
    RaceClock clock;

    void step(const RaceClock &ours, double ms)
    {
        if (!clock.known() || !ours.known()) return;
        const double missing = clock.ahead() - ours.ahead() - shown_;
        if (!known_ || std::fabs(missing) > 250) { shown_ += missing, speed_ = 0, known_ = true; return; }
        speed_ += (missing / 500 - speed_) * (1 - std::exp(-ms / 125));
        shown_ += speed_ * ms;
    }
    bool known() const { return known_; }
    double ahead() const { return shown_; }     // of ours, ms

private:
    double shown_ = 0, speed_ = 0;
    bool known_ = false;
};
