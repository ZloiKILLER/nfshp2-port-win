// The world moves 60 times a second; pictures come at any rate between two of its steps.
#pragma once

namespace app {

inline constexpr double kStepSeconds = 1.0 / 60.0;

class StepClock {
public:
    // How many steps the world is behind after `seconds` more. A long stop (a window being dragged, a debugger) is not made up for.
    int advance(double seconds);
    // Where the picture is between the last two steps: 0 the one before, 1 the last.
    float fraction() const { return static_cast<float>(left_ / kStepSeconds); }

private:
    static constexpr int kMostSteps = 6;                // at once: a tenth of a second
    double left_ = 0;                                   // seconds since the last step
};

} // namespace app
