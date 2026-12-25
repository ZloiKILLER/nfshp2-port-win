// One picture without a window.
#pragma once
#include <memory>
#include <string>

#include "app/options.h"
#include "app/stage.h"
#include "app/viewer_settings.h"
#include "core/files.h"
#include "core/image.h"
#include "core/result.h"

namespace app {

struct Shot {
    core::Image picture;
    render::FrameTimes times;
};
// Loads the track with its cars, puts the camera, lets the world go for `options.after` seconds and draws. `settings`: the player's.
core::Result<Shot> take_shot(const ShotOptions &options, const ViewerSettings &settings, const core::FileTree &data);

// The same, written to options.file. What the program returns.
int run_shot(const ShotOptions &options);

} // namespace app
