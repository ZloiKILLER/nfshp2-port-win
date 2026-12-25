#include "app/stage.h"

#include <algorithm>
#include <thread>
#include <utility>

#include "import/cars.h"

namespace app {
namespace {

// Loading may take its time: it leaves some of the processor to the pictures.
unsigned half_the_threads() { return std::max(1u, std::thread::hardware_concurrency() / 2); }

} // namespace

Stage::Stage(const core::FileTree &data, std::vector<std::string> grid) : loading_jobs_(half_the_threads()), world_(std::move(grid), disc::list_cars(data)) {}

core::Result<std::unique_ptr<Stage>> Stage::create(render::RendererSetup setup, const core::FileTree &data, std::vector<std::string> grid)
{
    std::unique_ptr<Stage> stage(new Stage(data, std::move(grid)));
    setup.jobs = &stage->drawing_jobs_;
    auto renderer = render::Renderer::create(setup);
    if (!renderer) return core::Error{renderer.error()};
    stage->renderer_ = std::move(*renderer);

    stage->program_ = make_program_assets();
    const auto library = stage->renderer_->add_library(stage->program_.library);
    if (!library) return core::Error{library.error()};
    stage->falling_ = {{*library, stage->program_.drop}, {*library, stage->program_.flake}};
    stage->letters_ = choose_letters(*stage->renderer_, data, stage->loading_jobs_, stage->program_, *library);
    stage->loader_ = std::make_unique<Loader>(*stage->renderer_, data, stage->loading_jobs_);
    return stage;
}

Stage::Arrived Stage::take_news()
{
    Arrived arrived;
    Loader::News news = loader_->take();
    arrived.troubles = std::move(news.troubles);
    if (news.track) {
        arrived.track = true;
        if (auto old = world_.take_track(std::move(news.track))) old_tracks_.push_back(std::move(old));
    }
    if (news.drivers) world_.take_drivers(std::move(news.drivers));
    for (auto &car : news.cars) world_.take_car(std::move(car));
    if (world_.track())                                 // the track comes first: a road without cars is a picture, cars without a road are none
        for (const std::string &name : world_.wanted_cars()) loader_->ask(name);
    return arrived;
}

core::Result<bool> Stage::submit(const PictureRules &rules, int width, int height, const OverlayText *overlay)
{
    make_frame(world_, rules, falling_, frame_);
    if (overlay) write_overlay(frame_.quads, ScreenText(letters_.font, letters_.library), width, height, *overlay);
    const auto done = renderer_->submit(frame_);
    if (!done) return done;
    // The renderer has this frame now, so nothing shows what the last step let go of.
    for (auto &t : std::exchange(old_tracks_, {})) loader_->give_back(std::move(t));
    for (auto &c : std::exchange(old_cars_, {})) loader_->give_back(std::move(c));
    old_cars_ = world_.take_unused_cars();              // given back after the next one: this frame may still have them
    return done;
}

} // namespace app
