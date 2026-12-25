// What pictures cost, for the log: every ten seconds the means of all of them, and the heaviest one by itself. A mean does not show the
// moment that was slow.
#pragma once
#include <string>
#include <vector>

#include "render/renderer.h"

namespace render {

class TimeLog {
public:
    void planned(double ms);            // a step was made ready to be drawn
    std::vector<std::string> add(const FrameTimes &t, double now);              // now: seconds. The lines, if it is time for them

private:
    double since_ = -1;
    int pictures_ = 0, steps_ = 0;
    double plan_ms_ = 0, longest_plan_ms_ = 0;
    FrameTimes sum_, heaviest_;
    std::uint64_t draws_ = 0, triangles_ = 0;
};

} // namespace render
