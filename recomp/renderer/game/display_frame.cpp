// A frame of the game's: its own eDisplayFrame (src/EcstasyE_small.cpp) with the PS2's part left out: no render stages, no lists for the
// GS, no texture transfers, no culling. What is called and in which order is the game's, so all it does beside drawing (animations of its
// menus, its cameras, its random numbers) goes on as before.
#include "game/marks.h"
#include "game/old_file.h"
#include "game/steps60.h"
#include "game/scene.h"
#include "game/wide.h"

u32 g_frame_no;

namespace game {

Drawing g_drawing;

u32 call(u32 function, Words w) { return pc_call(function, w.a0, w.a1, w.a2, w.a3, w.t0); }

u32 call_floats(u32 function, u32 a0, float f12, float f13, float f14)
{
    Ctx &c = *g_pc_ctx;
    const Ctx saved = c;
    c.r[4].d[0] = sx32(a0);
    c.f[12].f = f12, c.f[13].f = f13, c.f[14].f = f14;
    c.r[29].d[0] -= 0x200;
    ps2_call(c, function);
    const u32 result = c.r[2].w[0];
    c = saved;
    return result;
}

u32 target_of(u32 view)
{
    if (!LB(view + 4)) return 0;
    const u32 target = LW(view + 48);
    return target && LW(target + 8) ? target : 0;
}

namespace {

constexpr int kFirstPlayer = 1, kSecondPlayer = 2, kMirror = kMirrorView;

void draw_to(Stage stage, u32 view, u32 target)
{
    call(fn::eSetCurrentView, {view});
    call(fn::eSetCurrentRenderTarget, {target});
    g_drawing = {stage, view, target, static_cast<int>(LW(view)), static_cast<int>(LW(target))};
}

// Every player's view that is drawn, and the mirror's.
template <class F>
void each_view(Stage stage, int first, int last, F &&draw)
{
    for (int id = first; id <= last; ++id) {
        const u32 view = view_at(id), target = target_of(view);
        if (!target) continue;
        draw_to(stage, view, target);
        draw(view, id);
    }
    g_drawing = {};
}

void set_up()
{
    if (const u32 mode = call(fn::GetVideoMode); LW(var::eCurrentVideoMode) != mode) call(fn::eSetDisplaySystem, {mode});
    call(fn::MaybeChangeViewMode);
    const u32 buffers = LW(var::DisplayBufferMode);
    SW(var::PreviousDisplayBufferMode, buffers);
    for (int id = 15; id <= 21; ++id) SW(target_at(id) + 0x38, LW(var::InGameFlag) ? 49 : 58);          // the depth's format: ZMax goes by it
    const u32 parameters = var::BufferParameters + (buffers * 2 + LW(var::CurrentHalfOffset)) * 92;
    SW(var::CurrentBufferParameters, parameters);
    for (int id = 0; id < kTargetCount; ++id)
        call(fn::UpdateGifTags, {target_at(id), LW(parameters), LW(parameters + 4), LW(parameters + 8), LW(parameters + 12)});
    call(fn::TweakerCheck, {var::FrameEffects});
    if (LW(var::EnvironmentMappingEnable)) call(fn::UpdateEnvironmentMapCameras);
    call(fn::elBeginFrame);
    for (int id = 0; id < kViewCount; ++id) call_floats(fn::CalculateViewMatricies, view_at(id), 0);
    call(fn::FlailerBeginFrame, {var::TheFlailerRenderManager});
}

void draw_layers(Stage stage, int first, int last)
{
    const u32 view = view_at(0), target = target_of(view);
    if (!target) return;
    draw_to(stage, view, target);
    for (int layer = first; layer >= last; --layer)
        if (call(fn::RenderLayer, {var::TheFlailerRenderManager, static_cast<u32>(layer), view})) flat_flush();
}

void draw_world()
{
    for (int id = kFirstPlayer; id <= kMirror; ++id) call(fn::SetupWorldLightContext, {view_at(id)});
    each_view(Stage::world, kFirstPlayer, kMirror, [](u32 view, int id) {
        call(fn::DrawNisObjects, {view});
        g_drawing.stage = Stage::sun;
        call(fn::StuffSun, {view});
        g_drawing.stage = Stage::world;
        marks_draw(LW(view + 80), view);
        call(fn::RenderHudIntercepts, {view});
        call(fn::RenderTrackMarkers, {view});           // (the game draws them twice; so did it on the PS2, one over the other)
        if (id != kMirror) call(fn::RenderTrackRoutes, {view});
        g_drawing.runs_along = true;                    // the line that shows the road ahead, and the one of a zone's preview
        call(fn::RenderCameraMovers, {view});
        call(fn::RenderPlayers, {view});
        g_drawing.runs_along = false;
        call(fn::RenderWorldObjects, {view});
        call(fn::RenderFlailerModels);
        call(fn::eRenderWorldLightFlares, {view});
        call(fn::RenderEffects, {var::FrameEffects, view});
        call(fn::RenderEffects, {var::WorldEffects, view});
    });
    each_view(Stage::cars, kFirstPlayer, kMirror, [](u32 view, int) {
        call(fn::RenderCars, {view});
        const AsForOnePlayer whole;
        call(fn::RenderFrontEndCars, {view, 0, 1, 1, 1});
        call(fn::RenderFrontEndCars, {view, 1, 0, 0, 1});
    });
    // whatever the current target was, these squares are in the mirror's numbers
    g_drawing = {Stage::mirror_frame, view_at(kMirror), target_at(7), kMirror, 7};
    call(fn::OverlayRVMImages);
    each_view(Stage::dashboards, kFirstPlayer, kMirror, [](u32 view, int) { call(fn::RenderDashboards, {view}); });
}

void draw_menus()
{
    call(fn::SuspendRenderEggs);
    const u32 view = view_at(0), target = target_of(view);
    if (target) {
        draw_to(Stage::layers, view, target);
        call(fn::DisplayRVMs, {view});
        flat_flush();
        draw_layers(Stage::layers, 15, 0);
        draw_layers(Stage::layers, 19, 16);
        draw_layers(Stage::layers, 28, 25);
        call(fn::StuffDemoPolys);
        for (u32 n = 0; n < LW(var::NumPlayers); ++n) call(fn::RenderTrackMap, {LW(var::pPlayersByIndex + n * 4)});
        flat_flush();
        call(fn::DisplayLetterBoxes);
        flat_flush();
    }
    g_drawing = {};
    call(fn::FlailerEndFrame, {var::TheFlailerRenderManager});
    call(fn::ResumeRenderEggs);
}

// The game's step is one refresh of its screen long, or two: it waits for the end of it here.
void wait_for_the_screen()
{
    const u32 refreshes = LW(var::InGameFlag) && LW(var::LockTo30FPS) ? 2 : 1;
    while (LW(var::eVBlankCounter) - LW(var::PreviousVBLCount) < refreshes) call(fn::WaitUntilVSync);
    SW(var::PreviousVBLCount, LW(var::eVBlankCounter));
}

} // namespace
} // namespace game

void HOOK_eDisplayFrame__Fv(Ctx &c, void (*)(Ctx &))
{
    using namespace game;
    g_pc_ctx = &c;
    fixes_before_frame(c);
    pc_paint_buttons();                 // the device changes in a race too
    void pc_photo_before_draw();
    pc_photo_before_draw();             // Photo Mode: the lens of the replays' views
    wide_begin_frame();
    {
        Phase timed(PH_DISPLAY);
        set_up();
        scene_begin();
        if (LW(var::CurrentGameFlowState) == 3)         // a menu's showroom: the cars' mirror images in its floor
            each_view(Stage::menu_cars, kFirstPlayer, kSecondPlayer, [](u32 view, int) { call(fn::RenderFrontEndCars, {view, 1, 0, 1, 0}); });
        each_view(Stage::sky, kFirstPlayer, kMirror, [](u32 view, int) { call(fn::StuffSky, {view}); });
        draw_layers(Stage::back_layers, 24, 20);
        draw_world();
        scene_filters();
        draw_menus();
        scene_end();
    }
    call(fn::eSetCurrentView, {0});
    call(fn::eSetCurrentRenderTarget, {0});
    phase_view(-1);
    phase_frame();
    ++g_frame_no;
    window_cursor_frame();              // through the logos and the film nothing reads the pad, which asks for it otherwise

    wait_for_the_screen();
    call(fn::eSwapScreenBuffers);
    call_floats(fn::DoTimeStep, var::FrameEffects, 0.016666668f * loop_step().part);         // a sixtieth a picture, 30 of them a second in a race
    call(fn::UpdateTextureAnimations);
    for (int id = 0; id < kTargetCount; ++id)
        for (u32 at = 0x78; at <= 0x88; at += 4) SW(target_at(id) + at, 0);
    call(fn::eSwapFrameMallocBuffers);
    call(fn::eSwapDynamicFrameMemory);
    SW(var::eFrameCounter, LW(var::eFrameCounter) + 1);
}
