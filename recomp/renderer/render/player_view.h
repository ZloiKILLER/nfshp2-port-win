// The picture of one player's view, from the empty depth to the finished world: render/renderer.h tells the order.
#pragma once
#include <memory>
#include <span>

#include "render/card/frame.h"
#include "render/card/texture_table.h"
#include "render/culling.h"
#include "render/joined.h"
#include "render/settings.h"
#include "render/shadows.h"
#include "render/small_smoke.h"
#include "render/smaa_tables.h"
#include "render/step.h"
#include "render/view_math.h"

namespace render {

// What all views of a picture draw with.
struct PictureContext {
    Memory &memory;
    TextureTable &textures;
    Culling &culling;
    const SmaaTables &smaa;
    const PictureFormats &formats;
    const RenderSettings &settings;
    DrawnFrame &frame;
    Commands &commands;
    const Step &step;
    const Shadows &shadows;
    Image *side_mirrors = nullptr;      // the map of the cars' side mirrors' shadows, and what the paint knows of them; null: there are none
    Slice side_mirror_pairs{};
    const Buffer *skinned = nullptr;
    std::span<const Vec2> slides;       // by Step::scrolls
    Image *black = nullptr;             // a black pixel
    Image *black_cube = nullptr;
    float fraction = 1;
    double seconds = 0;                 // the clock of what moves by itself in the scenery
    double now = 0;                     // the scene's clock
    bool cull_on_card = true;
    bool occlusion = true;
    float past_white = 1;               // past_white.glsl
    Told &told;
    Buffer *world_depth_to = nullptr;   // where the depth of the world without cars is copied, if anyone asked
};

std::vector<ObjectRecord> place_movers(const PictureContext &c, const ViewPlan &plan, core::Vec3 eye);
// An image of the kind wanted in `slot`; an older one of another kind goes when the pictures that use it are done.
bool ensure(const PictureContext &c, std::shared_ptr<Image> &slot, const ImageInfo &info);

struct Around {                         // what the paint and the glass of a view reflect
    std::shared_ptr<Image> picture;     // round or a cube: axes.by. Null: nothing
    AroundAxes axes;
};
// No depth: black instead. past_white: how many times white the lightest of the view may be.
Set view_set(const PictureContext &c, const ViewData &view, const Around &around, Image *depth, float past_white = 1);

class PlayerView {
public:
    // The world, up to the point where only compose() is left. size: of the world's picture; fits: its place in the window is as large;
    // number: which player; place: where it is shown, pixels of the window.
    core::Result<bool> draw(PictureContext &c, const ViewPlan &plan, const ViewMath &still, Extent size, bool fits, const Around &around, std::size_t number,
                             const Rect &place);

    // Inside a pass over the window: the finished picture into its place there, with the scene's colours.
    void compose(const PictureContext &c, const ViewPlan &plan, const PixelRect &place) const;

    Image *depth() const { return depth_.get(); }
    const ViewMath &math() const { return math_; }
    const SmokeDrawn &smoke() const { return small_smoke_.drawn(); }

private:
    bool make_pictures(const PictureContext &c, Extent size);
    float whole_height() const { return static_cast<float>(size_.height) / math_.camera.share; }        // of all players' pictures together
    core::Result<bool> ready_marks(const PictureContext &c);
    void pyramid(const PictureContext &c);
    void occlusion(const PictureContext &c);
    void air(const PictureContext &c, const ViewPlan &plan, bool shaded, bool sky) const;
    void trail(const PictureContext &c, const ViewPlan &plan);
    void see_through(const PictureContext &c, const ViewPlan &plan, const CulledDraws &culled, SurfaceDraws &draws, const Set &seen_from, PassInfo pass) const;
    void focus(const PictureContext &c);
    void smooth_edges(const PictureContext &c, bool fits);
    bool make_small_pictures(const PictureContext &c);
    void bloom(const PictureContext &c);
    struct LastStep { Pipe plain, smooth, sharp; };
    void finish(const PictureContext &c, const ViewPlan &plan, const LastStep &step, bool to_window) const;

    ViewMath math_;                     // as it is drawn: with JoinedPictures, through another point of the pixels each time
    Extent size_{};
    std::shared_ptr<Image> color_, depth_, pyramid_, ladder_, lost_, lost_smooth_, edges_, weights_, smooth_;
    SmallSmoke small_smoke_;
    std::shared_ptr<Image> trail_;      // the world's picture as it was shown last, its trail with it
    double trail_seconds_ = -1;         // when that was; below 0: it holds nothing
    JoinedPictures joined_;
    std::shared_ptr<Image> glow_half_, glow_across_, glow_;             // the soft picture for the focus, then the bloom
    std::shared_ptr<Image> finished_;   // while a photograph's look goes over it: the world, all but that
    std::uint32_t pictures_ = 0;
    bool photographed_ = false;
    std::shared_ptr<Buffer> seen_;      // which of the scenery's submeshes were in the picture last time
    std::weak_ptr<const StockScenery> seen_scenery_;                    // whose: its address alone may be another's by now
    bool edges_weighed_ = false;        // what `world_` still lacks is their last step
    Image *world_ = nullptr;            // the finished world, for all that comes after its edges
    Vec2 shown_{1, 1};                  // how large it is shown, pixels of the window
};

} // namespace render
