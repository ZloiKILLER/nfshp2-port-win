// What the game draws in one of its frames, on its way to the renderer. The game's functions run as they are; at the places where they
// drew for the PS2 (hooks.txt) they are heard here instead, and at the frame's end all of it becomes one render::Frame.
//
//   display_frame.cpp   the frame: the game's own order of calls
//   scene.cpp           the frame's parts put together and handed over
//   views.cpp           cameras, fog, focus, colours
//   objects.cpp         models drawn by the game: cars, drivers, props, dashboards, showrooms
//   models.cpp          a model in the game's memory -> a model of the renderer, once
//   pictures.cpp        a picture in the game's memory -> a picture on the card, once
//   track.cpp           the track: read from the disc once a load; what of it is hidden now
//   flat.cpp, wide.cpp  menus, gauges, letters, movies
//   effects.cpp         smoke, sparks, flares, strips made vertex by vertex
//   marks.cpp           tyre marks
//   engine.cpp          the renderer's own thread
#pragma once
#include <cstdint>
#include <vector>

#include "game/game.h"
#include "render/frame.h"
#include "render/renderer.h"

namespace game {

enum class Stage : unsigned char {
    none,
    menu_cars,                          // the showroom behind a menu
    sky,
    back_layers,                        // menu layers that lie behind the 3D
    world,
    sun,
    cars,
    mirror_frame,                       // what is drawn over the mirror's picture
    dashboards,
    filters,                            // colours and trails over a player's view
    layers,                             // menus and gauges
};

struct Drawing {                        // what the game draws now
    Stage stage = Stage::none;
    u32 view = 0, target = 0;           // eView, eRenderTarget
    int view_id = 0, target_id = 0;
    bool runs_along = false;            // strips drawn now are the same ones as in the step before, farther on their way
};
extern Drawing g_drawing;

inline constexpr int kViewCount = 10, kTargetCount = 22, kMirrorView = 3;       // views 1 and 2 are the players'
inline std::uint8_t view_bit(int id) { return render::only_in(id == kMirrorView ? render::ViewKind::mirror : id == 2 ? render::ViewKind::player_two : render::ViewKind::main); }
inline u32 view_at(int id) { return var::eViews + static_cast<u32>(id) * 128; }
inline u32 target_at(int id) { return var::RenderTargets + static_cast<u32>(id) * 176; }
u32 target_of(u32 view);                // the target a view is drawn into this frame, 0: it is not drawn

// While it lives the game draws a view of two players as it draws a single player's. For the split screen it spared the PS2: a car counted as
// 0.7 of its size (a coarser body, no reflection, gone sooner), a driver showed from nearer, a showroom's floor had no mirror image.
class AsForOnePlayer {
public:
    AsForOnePlayer() : mode_(LW(var::CurrentViewMode)) { if (mode_ == kSplit) SW(var::CurrentViewMode, kOne); }
    ~AsForOnePlayer() { SW(var::CurrentViewMode, mode_); }
    AsForOnePlayer(const AsForOnePlayer &) = delete;
    AsForOnePlayer &operator=(const AsForOnePlayer &) = delete;

private:
    enum : u32 { kOne = 1, kSplit = 3 };                // EVIEWMODE
    u32 mode_;
};

// ---- the collectors, each: begin, heard from the hooks, end ----
void scene_begin();
void scene_filters();                   // colours over a player's view, the trail of a boost
void flat_flush();                      // a layer of menus or gauges is complete: its pieces get their order
void scene_end();                       // the frame's end: everything goes to the renderer's thread

} // namespace game
