#include "app/letters.h"

#include <string>
#include <utility>

#include "app/controls.h"
#include "app/screen_text.h"
#include "core/log.h"
#include "import/interface.h"
#include "import/loading.h"

namespace app {

Letters choose_letters(render::Renderer &renderer, const core::FileTree &data, core::JobPool &jobs, const ProgramAssets &program, world::LibraryId program_library)
{
    disc::Loading loading(data, jobs);
    auto screens = disc::load_interface(loading, "GLOBAL/GLOBALB.BUN");
    if (!screens) {
        core::log_info("plain letters: {}", screens.error());
        return {program.letters, program_library};
    }
    std::string needed = "0123456789.,:-()/";
    for (const KeyLine &k : key_list()) needed += k.keys + k.meaning;
    for (const world::Font &font : screens->fonts) {
        if (!font.texture.valid() || !has_letters(font, needed)) continue;
        // Its picture alone goes to the card.
        world::AssetLibrary one;
        one.name = "letters " + font.name;
        one.textures.push_back(std::move(screens->assets.textures[font.texture.index]));
        const auto library = renderer.add_library(one);
        if (!library) break;
        Letters letters{font, *library};
        letters.font.texture = world::TextureId{0};
        core::log_info("letters: {}", font.name);
        return letters;
    }
    core::log_info("plain letters: none of the {} fonts of the data has them all", screens->fonts.size());
    return {program.letters, program_library};
}

} // namespace app
