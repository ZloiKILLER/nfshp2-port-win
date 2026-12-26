#include "game/scene.h"

#include <chrono>
#include <ctime>

#include "core/log.h"
#include "game/effects.h"
#include "game/engine.h"
#include "game/ferns.h"
#include "game/flat.h"
#include "game/marks.h"
#include "game/models.h"
#include "game/objects.h"
#include "game/old_file.h"
#include "game/pictures.h"
#include "game/track.h"
#include "game/views.h"
#include "memwatch.h"
#include "native.h"

int pc_photo_filter();                                  // recomp/runtime/photomode.cpp
int pc_photo_own_effect();
bool pc_photo_chrome();

namespace game {
namespace {

// Photo Mode's filter and effect; its chrome cars, and the game's own cheat of that name.
void photograph(render::ScreenEffects &e)
{
    e.photo.look = pc_photo_filter();
    e.photo.effect = pc_photo_own_effect();
    if (e.photo.effect) {                               // the tape shows the day and the time
        const std::time_t now = std::time(nullptr);
        std::tm t{};
        localtime_s(&t, &now);
        e.photo.date = t.tm_mday + 32 * (t.tm_mon + 1) + 512 * (t.tm_year - 100);
        e.photo.minutes = t.tm_hour * 60 + t.tm_min;
    }
    const bool cheat = LW(0x32f70c) == LW(0x32f710) && LW(0x32f718) == 0;
    e.chrome = cheat ? 1.0f : pc_photo_chrome() ? 0.55f : 0.0f;
}

} // namespace

void scene_begin()
{
    (void)engine();
    memwatch_frame();
    views_begin();
    track_begin();
    const u32 flow = LW(var::CurrentGameFlowState);
    pictures_for_race(flow == 5, flow == 5 || flow == 6 ? static_cast<int>(LW(var::TheRaceParameters)) : 0);
    objects_begin();
    effects_begin();
    marks_begin();
    flat_begin();
}

void scene_end()
{
    g_drawing = {};
    render::Frame frame;
    static double seconds;                              // a step is one refresh of the game's screen, or two
    frame.previous_seconds = seconds;
    seconds += LW(var::InGameFlag) && LW(var::LockTo30FPS) ? 1.0 / 30 : 1.0 / 60;
    frame.seconds = seconds;
    frame.real_seconds = (LW(var::RealTimeFrames) + 0.25) / 60;         // it counts the screen's refreshes that went by; a quarter past, so that no rounding is before
    static double in_race;                              // the world's clock: it stands in a pause and runs slowly in slow motion
    const double before = in_race;
    in_race = static_cast<double>(read_float(var::WorldTimeSeconds));
    frame.scene_seconds = in_race;
    frame.previous_scene_seconds = in_race >= before && in_race - before < 0.1 ? before : in_race;
    frame.animation_step = g_cfg.track_anim ? 0 : 1.0 / 30;             // Track Animations: Default, wheels and flags as the game has them

    const u32 room = LW(var::pTextureInfoCarSelectEnvMap);
    const Picture *showroom = LW(var::CurrentGameFlowState) == 3 && room ? picture_of(room) : nullptr;

    std::vector<Change> changes;
    const auto start = std::chrono::steady_clock::now();
    models_flush(changes);                              // asks for its pictures while it is made
    pictures_flush(changes);
    const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    double unpacked = 0;
    std::uint32_t pictures = 0;
    native_texture_take_time(unpacked, pictures);       // while the game drew
    if (took + unpacked > 5) core::log_info("the step's new things took {:.0f} ms, and {:.0f} ms before that to unpack {} pictures", took, unpacked, pictures);
    frame.surroundings = ref_of(showroom);
    std::vector<render::VisibleInstance> shown[kViewCount];
    objects_end(frame, shown);
    views_end(frame, shown);
    if (const Track *track = track_now()) {
        frame.scenery = track->scenery;
        if (track->scene.sun.present) {
            frame.sun.position = track->scene.sun.position;
            frame.sun.spot = track->scene.sun.spot;
            frame.sun.layers = track->scene.sun.layers;
            frame.sun.library = track->library;
        }
        track_faces(frame);
        ferns_end(frame, *track);
    }
    photograph(frame.effects);
    objects_shadows(frame);
    effects_end(frame);
    flat_end(frame);
    engine_give(std::move(frame), std::move(changes));
}

} // namespace game
