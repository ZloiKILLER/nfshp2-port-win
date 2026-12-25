#include "app/tyre_marks.h"

#include <algorithm>

namespace app {
namespace {

constexpr float kWhole = 10, kGone = 5;                 // points of the game's screen to a metre

} // namespace

float mark_seen(float strength, float away, float view_h)
{
    const float size = kMarksFarther * view_h / std::max(away, 1.0f);
    const float lost = std::clamp((kWhole - size) / (kWhole - kGone), 0.0f, 1.0f);
    return std::max(strength - lost, 0.0f);             // what is lost is taken off, so a faint mark goes first, as in the game
}

float marks_reach(float view_h) { return kMarksFarther * view_h / kGone; }

} // namespace app
