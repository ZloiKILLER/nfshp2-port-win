// The program's own pictures: plain letters, a flake of snow, a drop of rain.
#pragma once
#include "world/assets.h"
#include "world/font.h"

namespace app {

struct ProgramAssets {
    world::AssetLibrary library;
    world::Font letters;
    world::TextureId flake, drop;
};
ProgramAssets make_program_assets();

} // namespace app
