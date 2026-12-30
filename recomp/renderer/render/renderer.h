// The renderer. No console, no window messages, no game rules: it is told what the world looks like and draws it.
//
// The order of a picture: views with pictures of their own; then for each player's view the world without cars, the sky and what of the
// world is see-through but not sorted by distance, as wet roads (the depth of all that is kept: ambient occlusion reads only that), the
// cars, their shadows, the air (occlusion and fog in one pass), the other see-through things, the post effects; then the quads.
//
// Threads: submit, draw, resize, set_settings and read_* on one thread (the one that made it). add_* and remove_* may come from one
// other thread at the same time, so a loading screen can move.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/image.h"
#include "core/jobs.h"
#include "core/native_window.h"
#include "core/result.h"
#include "render/frame.h"
#include "render/settings.h"
#include "world/assets.h"
#include "world/instance.h"
#include "world/surface_ranks.h"

namespace render {

enum class CardApi : std::uint8_t {      // the two ways to talk to a graphics card: the pictures are the same
    vulkan,
    direct3d11,                         // Windows only
};

struct RendererSetup {
    CardApi api = CardApi::vulkan;
    core::NativeWindow window;          // system none: pictures go to read_picture only
    int width = 1280;                   // pixels
    int height = 720;
    std::string gpu;                    // a part of the card's name; empty: the best one
    core::JobPool *jobs = nullptr;      // threads it may use; lives longer than the renderer. None: it works on the caller's alone
    std::filesystem::path cache_folder; // where the drivers' finished pipelines are kept between two runs; empty: nowhere
    bool checks = false;                // the system's own checks of how the card is talked to, if installed; their complaints are errors in the log
    bool counts_draws = true;           // false: the card never says itself how many things it draws, for a driver that hangs on it (Vulkan)
    RenderSettings settings;
};

struct DeviceInfo {
    std::string name;
    std::uint32_t vendor = 0;
    std::uint32_t device = 0;
    bool integrated = false;
    bool hdr = false;
    std::uint64_t memory_bytes = 0;     // its own
    std::string lacks;                  // what the renderer cannot do without and this card has not; empty: it can draw
};

struct FrameTimes {                     // of the last picture whose numbers have come back
    double cpu_ms = 0;                  // inside draw, until the picture is with the card
    double card_wait_ms = 0;            // of it: until the card was done with the last picture but one
    double window_wait_ms = 0;          // of it: until the window had a picture to draw into
    double show_ms = 0;                 // after it: giving the picture to the window
    double gpu_ms = 0;
    double gpu_free_ms = 0;             // from the end of the picture before to the beginning of this one the card did nothing for us
    double smoke = 0;                   // how many times the squares of smoke would cover the players' pictures
    double smoke_smaller = 0;           // of it: drawn into smaller pictures (small_smoke.h)
    struct Pass {
        std::string name;
        double gpu_ms = 0;
    };
    std::vector<Pass> passes;
    std::uint32_t draws = 0;
    std::uint32_t triangles = 0;
};

enum class DrawResult : std::uint8_t {
    drawn,
    skipped,                            // no window area to draw to (minimised) or no frame yet
    lost,                               // the card is gone: make a new renderer
};

enum class Depth : std::uint8_t {
    world,                              // without cars and whatever else has InstanceFlag::no_ao
    all,
};

core::Result<std::vector<DeviceInfo>> list_devices(CardApi api);

class Renderer {
public:
    static core::Result<std::unique_ptr<Renderer>> create(const RendererSetup &setup);
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;

    const DeviceInfo &device() const;
    void resize(int width, int height); // 0: nothing is drawn until it grows
    void set_settings(const RenderSettings &settings);

    // What is drawn. A library is copied to the card; the caller may free it afterwards. Removing waits until no picture uses it.
    core::Result<world::LibraryId> add_library(const world::AssetLibrary &assets);
    void remove_library(world::LibraryId library);
    // Things that never move, all of models of `library`; `VisibleInstance::index` counts them in this order.
    // ranks: which of its surfaces in one plane lie on top; none: no two do.
    core::Result<SceneryId> add_scenery(world::LibraryId library, std::span<const world::Instance> instances, const world::SurfaceRanks &ranks = {});
    void remove_scenery(SceneryId scenery);

    // A copy of a mesh whose vertices change: a dented body, a bent traffic sign. `first` counts vertices of the mesh.
    core::Result<world::DynamicMeshId> add_dynamic_mesh(world::LibraryId library, world::MeshId mesh);
    void update_dynamic_mesh(world::DynamicMeshId mesh, std::uint32_t first, std::span<const world::Vertex> vertices);
    void remove_dynamic_mesh(world::DynamicMeshId mesh);

    // A picture that changes: a movie. RGBA as world::Texture's, one level.
    core::Result<world::TextureRef> add_picture(int width, int height);
    void update_picture(world::TextureRef picture, std::span<const std::uint8_t> rgba);
    void remove_picture(world::TextureRef picture);
    // What a view with a picture of its own shows, for quads: the mirror on the screen. The same for as long as the renderer lives.
    world::TextureRef view_picture(ViewKind kind) const;

    // Once a world step: the renderer takes what it needs out of `frame` and does not keep it.
    core::Result<bool> submit(const Frame &frame);
    // Any number of times a step. fraction 0: the step before, 1: the step submitted.
    DrawResult draw(float fraction);
    bool lost() const;                  // the card is gone: nothing is drawn any more

    FrameTimes times() const;

    // The last picture drawn, as shown (without HDR), and its depth in metres ahead of the camera (the main view's, at the world's
    // picture size; the far distance where there is only sky). For tests, Photo Mode and screenshots: they wait for the card.
    core::Result<core::Image> read_picture();
    // The same as HDR has it, before the screen: RGBA in sRGB's curve carried on past 1, which is white. For tests: Diagnostics::past_white_alone.
    core::Result<std::vector<float>> read_light();
    // The same at the size the world is drawn at (RenderSettings::resolution_scale): Photo Mode's. part: of the window.
    core::Result<core::Image> read_photo(const Rect &part = {{0, 0}, {1, 1}});
    core::Result<core::FloatImage> read_depth(Depth which);

private:
    struct State;
    explicit Renderer(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

} // namespace render
