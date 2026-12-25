#include "app/step_clock.h"

#include <algorithm>

namespace app {

int StepClock::advance(double seconds)
{
    left_ += std::max(seconds, 0.0);
    int steps = static_cast<int>(left_ / kStepSeconds);
    if (steps > kMostSteps) {
        steps = kMostSteps;
        left_ = 0;
    } else {
        left_ -= steps * kStepSeconds;
    }
    left_ = std::clamp(left_, 0.0, kStepSeconds);
    return steps;
}

} // namespace app
