// One whole picture: every view of a step at a moment between its two times, then the menus and the HUD over it.
#pragma once
#include <array>
#include <memory>
#include <span>
#include <vector>

#include "render/plain_view.h"
#include "render/player_view.h"
#include "render/shadows.h"
#include "render/smaa_tables.h"

namespace render {

struct PictureOrder {
    std::shared_ptr<const Step> step;
    float fraction = 1;
    RenderSettings settings;
    bool cull_on_card = true, occlusion = true;
    Extent quads_in{};                  // the size of the window the quads are laid out for; 0: of the picture drawn into
    float past_white = 1;               // how many times white the lightest of the world may be: a window that shows more than white
    Buffer *world_depth_to = nullptr;   // copies of the main view's depth, 4 bytes a pixel, if anyone asked
    Buffer *all_depth_to = nullptr;
};

class PictureMaker {
public:
    // formats: stays the caller's, and may become others while the card has nothing to do.
    PictureMaker(Card &card, core::JobPool *jobs, const SmaaTables &smaa, const PictureFormats &formats)
        : memory_(card.memory()), textures_(card.textures()), smaa_(smaa), formats_(formats), culling_(card, jobs), shadows_(card.memory(), card.traits().merges_draws),
          on_cars_(card.memory(), card.traits().merges_draws) {}

    // The picture a mirror's view is drawn into, the same one for as long as its size stays; null if the frame has no such view.
    core::Result<std::shared_ptr<const StockPicture>> mirror_for(const Frame &frame);

    // Into `window`, which is left as a colour target. told: what the processor's culling counted.
    core::Result<bool> draw(const PictureOrder &order, DrawnFrame &frame, Commands &commands, Image &window, Told &told);

    Extent main_size() const { return main_size_; }                     // of the main view's own picture, the last drawn
    const world::Camera &main_camera() const { return main_camera_; }
    const SmokeDrawn &smoke() const { return smoke_; }                  // of all players, the last drawn

private:
    void skin(PictureContext &c);
    bool make_black_cube(PictureContext &c);
    void join_mirror(const PictureContext &c, const PlainView &mirror);

    Memory &memory_;
    TextureTable &textures_;
    SmaaTables smaa_;
    const PictureFormats &formats_;
    Culling culling_;
    Shadows shadows_, on_cars_;         // on_cars_: of the side mirrors
    std::array<PlayerView, 2> players_;
    std::array<Surroundings, 2> surroundings_;
    std::shared_ptr<Image> black_cube_; // for what reflects nothing
    std::shared_ptr<StockPicture> mirror_;
    std::shared_ptr<Image> mirror_depth_;
    JoinedPictures mirror_joined_;
    std::shared_ptr<Buffer> skinned_;
    Extent main_size_{};
    SmokeDrawn smoke_;
    world::Camera main_camera_;
};

PixelRect pixels_of(const Rect &place, Extent window);
Extent picture_size(const Rect &place, Extent window, float scale);         // of a view's own picture

} // namespace render
