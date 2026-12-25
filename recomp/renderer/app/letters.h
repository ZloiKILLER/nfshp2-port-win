// The letters the viewer writes with: the game's own if the data gives a font, else the plain ones.
#pragma once
#include "app/program_assets.h"
#include "core/files.h"
#include "core/jobs.h"
#include "core/result.h"
#include "render/renderer.h"
#include "world/font.h"

namespace app {

struct Letters {
    world::Font font;
    world::LibraryId library;                           // on the card
};
// `program`: the program's own pictures as they are on the card.
Letters choose_letters(render::Renderer &renderer, const core::FileTree &data, core::JobPool &jobs, const ProgramAssets &program, world::LibraryId program_library);

} // namespace app
