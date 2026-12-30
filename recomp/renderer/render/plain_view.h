// Views that are only looked at in small: the rear-view mirror and the six faces round a car. No occlusion, no soft edges; the mirror has
// the cars' shadows, the faces have none. Its pictures are joined where the players' are (PictureMaker::join_mirror).
#pragma once
#include <array>
#include <memory>
#include <span>
#include <vector>

#include "render/player_view.h"

namespace render {

struct PlainView {
    const ViewPlan *plan = nullptr;
    ViewMath math;
    Image *color = nullptr, *depth = nullptr;
    std::uint32_t layer = 0;
    Around around;
    std::size_t place = 0;              // CullJob::place
    const char *name = "";
    bool shadows = false;               // the depth picture can be read then
    bool keeps_depth = false;           // it is left to be read
};
core::Result<bool> draw_plain_views(PictureContext &c, std::span<const PlainView> views);

// What stands round a car, for its paint and glass: a cube of six faces.
class Surroundings {
public:
    // The faces of this step that are due. Drawn once a step, however many pictures it makes.
    void collect(PictureContext &c, std::uint8_t player, std::vector<PlainView> &out);
    // After they are drawn: the cube as a camera with these axes looks into it. Nothing if there never was a face.
    Around seen_by(const PictureContext &c, const Axes &camera) const;

private:
    std::shared_ptr<Image> cube_, depth_;
    std::array<bool, 6> has_{};
    core::Affine car_;                  // its axes, as the faces drawn last saw them
    std::uint64_t last_ = 0;            // Step::number
    std::size_t next_ = 0;
};

} // namespace render
