// A large cloud of smoke is drawn into a smaller picture of its own, and that is laid over the view where the cloud comes among the
// see-through things. Quality::medium of the particles: a quarter of the view's picture each way; smoke has little finer to show, and a
// sixteenth of its pixels is left. Quality::high, where the view's picture is larger than its place in the window: as large as that place,
// so nothing the window could show is lost. A small or thin cloud, and what has sharp edges, stays in the view's own picture: there the
// laying over would cost more.
#pragma once
#include <memory>
#include <span>
#include <vector>

#include "render/card/commands.h"
#include "render/settings.h"
#include "render/step.h"
#include "render/surface_draws.h"
#include "render/view_math.h"

namespace render {

struct PictureContext;                  // player_view.h
struct Around;
struct ViewData;                        // records.h

struct CloudSize {                      // on the picture, pixels
    float left = 0, top = 0, right = 0, bottom = 0;
    double drawn = 0;                   // by all of its squares together
    double around() const { return static_cast<double>(right - left) * static_cast<double>(bottom - top); }
};
CloudSize size_of_cloud(std::span<const ParticleRecord> puffs, const ViewMath &math, float fraction, Extent picture);
bool worth_its_own_picture(const CloudSize &cloud, float part);              // part: how many pixels each way a texel of it stands for

struct SmokeGrid {                      // the smaller picture, for a view whose own is `picture` and is shown as large as `shown`
    Extent size{};
    Vec2 part{1, 1};                    // pixels of the view's picture to a texel; 1: there is no smaller one
};
SmokeGrid smoke_grid(Quality particles, Extent picture, Extent shown);
PixelRect laid_over(const CloudSize &cloud, const SmokeGrid &grid, Extent picture);          // pixels of the view's picture
PixelRect texels_for(const PixelRect &laid, const SmokeGrid &grid);      // all of the smaller picture that laying over these pixels may look at, and some more

struct SmokeDrawn {                     // pixels of the views' pictures under the squares of smoke, each square by itself
    double all = 0;
    double smaller = 0;                 // of them: in smaller pictures
    double views = 0;                   // how many pixels the views' pictures have
};

class SmallSmoke {
public:
    // Before the pass the see-through things are in; the depth is all there and only read from now on.
    void draw(const PictureContext &c, const ViewPlan &plan, const ViewMath &math, Extent size, const SmokeGrid &grid, SurfaceDraws &draws, const ViewData &seen, const Around &around,
              Image &depth);
    const SmokeDrawn &drawn() const { return drawn_; }  // the last time

    std::size_t count() const { return clouds_.size(); }
    std::size_t run(std::size_t cloud) const { return clouds_[cloud].run; }             // of ViewPlan::see_through; ascending
    void lay(const PictureContext &c, std::size_t cloud, const ViewMath &math, Image &depth) const;     // inside that pass; binds its own things

private:
    struct Cloud {
        std::size_t run = 0;
        CloudSize size;
    };
    std::vector<Cloud> clouds_;         // the one at i is in the picture's layer i
    SmokeGrid grid_;
    SmokeDrawn drawn_;
    std::shared_ptr<Image> picture_;    // colour times alpha, and how much of what is behind is covered
    std::shared_ptr<Image> depth_;      // of the same size: what each texel is drawn against, smoke_depth.frag; without the water, which comes later
};

} // namespace render
