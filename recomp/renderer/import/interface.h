// Pictures and letters of the menus and the HUD.
#pragma once
#include <string_view>
#include <vector>

#include "core/result.h"
#include "import/loading.h"
#include "world/assets.h"
#include "world/font.h"

namespace disc {

struct InterfaceAssets {
    world::AssetLibrary assets;                         // textures only
    std::vector<world::Font> fonts;
};
// All pictures and fonts of one file.
core::Result<InterfaceAssets> load_interface(Loading &loading, std::string_view file);

} // namespace disc
