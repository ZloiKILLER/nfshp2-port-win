#include "app/lists.h"

#include <cstdio>

#include "app/card_choice.h"
#include "app/program_files.h"
#include "app/version.h"
#include "import/cars.h"
#include "import/tracks.h"
#include "render/renderer.h"

namespace app {

int show_version()
{
#if defined(__aarch64__) || defined(_M_ARM64)
    const char *processor = "arm64";
#else
    const char *processor = "x64";
#endif
    std::printf("%s %s (%s, %d-bit pointers, clang %d.%d)\n", kName, kVersion, processor, static_cast<int>(sizeof(void *) * 8), __clang_major__, __clang_minor__);
    return 0;
}

int show_list()
{
    for (const render::CardApi api : {render::CardApi::vulkan, render::CardApi::direct3d11}) {
        if (const auto cards = render::list_devices(api))
            for (const auto &c : *cards)
                std::printf("card by %s: %s%s, %.1f GB%s%s\n", name_of(api), c.name.c_str(), c.integrated ? " (in the processor)" : "", static_cast<double>(c.memory_bytes) / (1 << 30),
                            c.lacks.empty() ? "" : ", lacks ", c.lacks.c_str());
        else
            std::printf("cards by %s: %s\n", name_of(api), cards.error().c_str());
    }

    platform::SettingsFile settings(program_file("speed2.ini"));
    const core::FileTree data = game_data(settings);
    const auto tracks = disc::list_tracks(data);
    const auto cars = disc::list_cars(data);
    std::printf("data: %s\ntracks %d:", data.root().string().c_str(), static_cast<int>(tracks.size()));
    for (const auto &t : tracks) std::printf(" %d%s%s", t.number, t.name.empty() ? "" : " ", t.name.c_str());
    std::printf("\ncars %d:", static_cast<int>(cars.size()));
    for (const auto &c : cars) std::printf(" %s", c.c_str());
    std::printf("\n");
    return tracks.empty() || cars.empty() ? 1 : 0;
}

} // namespace app
