// Pictures laid on the ground under things (Frame::ground_shades): one box each, over what lies in it (shaders/ground_shade.*).
#pragma once
#include "render/card/frame.h"
#include "render/step.h"
#include "render/view_math.h"

namespace render {

// Inside a pass whose depth is only read, with what the surfaces see bound (SurfaceDraws::look_from). here: the view, by only_in().
void lay_ground_shades(DrawnFrame &frame, Commands &commands, const Step &step, float fraction, const ViewMath &view, Extent picture, std::uint8_t here);

} // namespace render
