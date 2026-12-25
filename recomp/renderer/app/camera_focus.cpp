#include "app/camera_focus.h"

#include <algorithm>

namespace app {

void set_focus(world::Camera &camera, float distance, float depth, int steps)
{
    camera.focus_near = camera.focus_far = camera.focus_fade = 0;
    if ((distance == 0 && depth == 0) || steps <= 0) return;
    constexpr float kDepthSteps = 2048, kNeverSoft = 1e6f, kTooNear = 8;                        // the last: near planes
    const float plane = std::max(camera.near_distance, 0.01f), first = distance - depth / 2, last = distance + depth / 2;
    camera.focus_near = first > kTooNear * plane ? 1 / first : kNeverSoft;
    camera.focus_far = 1 / std::max(last, plane);
    camera.focus_fade = static_cast<float>(steps) / kDepthSteps / plane;
}

} // namespace app
