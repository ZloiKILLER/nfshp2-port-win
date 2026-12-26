// Smooth edges out of the pictures before, Antialiasing::taa. Each picture looks through another point of its pixels, and what the ones
// before had seen of a place is moved to where it is now and joined with it: after a few of them a pixel shows all that lies in it, and a
// bar thinner than a pixel is as much there as it is thin, where one picture alone has it or not. What was not in sight before begins anew.
#pragma once
#include <array>
#include <memory>

#include "render/card/memory.h"
#include "render/step.h"
#include "render/view_math.h"

namespace render {

struct PictureContext;

class JoinedPictures {
public:
    // Before a view is drawn, and what it is to be drawn by.
    ViewMath begin(const PictureContext &c, const ViewPlan &plan, const ViewMath &still, Extent size);
    // The view, drawn into `color` and `depth`, with those before it; `cockpit`: how the dashboard was drawn. Null: there is no memory for it.
    Image *join(const PictureContext &c, const ViewPlan &plan, const ViewMath &cockpit, float cockpit_depth, Image &color, Image &depth);
    void forget() { *this = {}; }

private:
    void find_ways(const PictureContext &c, const ViewPlan &plan, const ViewMath &cockpit, float cockpit_depth, Image &depth);

    std::array<std::shared_ptr<Image>, 2> pictures_;    // in turn the ones before and this one with them; alpha: something that moves by itself
    std::shared_ptr<Image> ways_;       // how many pixels it has come since the picture before; 0: it stands in the world
    std::size_t last_ = 0;              // of the two
    std::uint32_t count_ = 0;           // how many are in it
    ViewMath still_, drawn_, before_;   // this one's as it is and as it is drawn, the last one's as it was
    double moment_ = 0, moment_before_ = 0, seconds_before_ = 0;        // the frames' clock, the scene's
};

} // namespace render
