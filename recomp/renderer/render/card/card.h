// A graphics card and all that is made on it: render/vulkan and render/d3d11 are the two ways to talk to one.
#pragma once
#include <filesystem>
#include <memory>
#include <string>

#include "core/jobs.h"
#include "core/native_window.h"
#include "render/card/frame.h"
#include "render/card/memory.h"
#include "render/card/texture_table.h"
#include "render/card/uploader.h"
#include "render/card/window.h"
#include "render/pipes.h"
#include "render/renderer.h"

namespace render {

struct CardSetup {
    core::NativeWindow window;          // system none: no window
    std::string gpu;                    // a part of its name; empty: the best one
    core::JobPool *jobs = nullptr;
    std::filesystem::path cache_folder;
    int anisotropy = 16;
    bool checks = false, shader_costs = false;
    bool counts_draws = true;           // false: CardTraits::counts_draws is false whatever the card can do
    bool empties_rest = false;          // true: CardTraits::empties_rest on any card, for tests
};

struct CardTraits {
    bool counts_draws = true;           // the number of draws may come from a buffer the card wrote
    bool empties_rest = false;          // the commands past that number are made empty too: a driver that misreads it draws nothing more
    bool merges_draws = false;          // a small draw costs it much: their triangles are gathered into one list first (render/gather.h)
};

class Card {
public:
    Card() = default;
    virtual ~Card() = default;          // waits for the card
    Card(const Card &) = delete;
    Card &operator=(const Card &) = delete;

    virtual const DeviceInfo &info() const = 0;
    virtual CardTraits traits() const = 0;
    virtual WindowFormats window_formats() const = 0;
    virtual void look_at_window_formats() = 0;          // once more: HDR may have been switched on in the system since
    virtual void wait_idle() = 0;

    virtual Memory &memory() = 0;
    virtual TextureTable &textures() = 0;
    virtual Copies &copies() = 0;
    virtual Window *window() = 0;       // null: there is none

    // Every pipe there is, before the first picture: nothing is compiled while driving.
    virtual core::Result<bool> make_pipes(const PictureFormats &formats) = 0;
    // The ones that draw into the finished picture and the window, once more for formats of another kind. The card must be idle.
    virtual bool change_window(const PictureFormats &formats) = 0;
    virtual core::Result<std::unique_ptr<DrawnFrame>> frame(std::shared_ptr<BufferPool> buffers) = 0;
};

bool called_like(const std::string &name, const std::string &part);          // a part of it, in any letters; an empty one is a part of all

namespace vulkan {
core::Result<std::unique_ptr<Card>> make_card(const CardSetup &setup);
core::Result<std::vector<DeviceInfo>> find_devices();
}
namespace d3d11 {
core::Result<std::unique_ptr<Card>> make_card(const CardSetup &setup);
core::Result<std::vector<DeviceInfo>> find_devices();
}

} // namespace render
