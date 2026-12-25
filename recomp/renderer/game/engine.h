// The renderer on a thread of its own. The game's thread hands it a frame a step and goes on; between two steps the thread draws as many
// pictures as Frame Rate asks for.
#pragma once
#include <functional>
#include <vector>

#include "core/jobs.h"
#include "render/renderer.h"

namespace game {

// Makes the renderer once there is a window to draw to; the first call waits for it. A card it does not work on ends the program with a
// message that says why.
render::Renderer &engine();

// Work for the renderer's thread, done before the frame it comes with: pictures and bodies that change.
using Change = std::function<void(render::Renderer &)>;

// Waits until the frame before has been taken.
void engine_give(render::Frame &&frame, std::vector<Change> &&changes);

struct WindowSize {
    int width = 0, height = 0;          // pixels it is drawn at now
};
WindowSize engine_window();
core::JobPool &engine_jobs();           // the renderer's worker threads, for a step's own work too
int engine_pictures_a_second();

} // namespace game
