// The renderer and everything that feeds it, for the window, for a picture without one, and for the self-test.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "app/frame_maker.h"
#include "app/letters.h"
#include "app/loader.h"
#include "app/overlay.h"
#include "app/viewer_world.h"
#include "core/files.h"
#include "core/jobs.h"
#include "core/result.h"
#include "render/renderer.h"

namespace app {

class Stage {
public:
    // `setup.jobs` is set here.
    static core::Result<std::unique_ptr<Stage>> create(render::RendererSetup setup, const core::FileTree &data, std::vector<std::string> grid);

    render::Renderer &renderer() { return *renderer_; }
    Loader &loader() { return *loader_; }
    ViewerWorld &world() { return world_; }
    core::JobPool &jobs() { return loading_jobs_; }

    // Puts what the loader has finished into the world, asks for the cars it lacks. Returns what went wrong since the last call.
    struct Arrived {
        bool track = false;
        std::vector<std::string> troubles;
    };
    Arrived take_news();

    // Hands the world as it stands now to the renderer.
    core::Result<bool> submit(const PictureRules &rules, int width, int height, const OverlayText *overlay);

private:
    Stage(const core::FileTree &data, std::vector<std::string> grid);

    // In the order they are made; they go the other way round: the loader ends before the renderer it works for.
    core::JobPool drawing_jobs_, loading_jobs_;
    std::unique_ptr<render::Renderer> renderer_;
    ProgramAssets program_;
    FallingLook falling_;
    Letters letters_;
    ViewerWorld world_;
    std::unique_ptr<Loader> loader_;
    std::vector<std::unique_ptr<StagedTrack>> old_tracks_;              // until a frame without them is submitted
    std::vector<std::unique_ptr<StagedCar>> old_cars_;
    render::Frame frame_;
};

} // namespace app
