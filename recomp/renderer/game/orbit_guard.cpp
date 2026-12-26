// Photo Mode's orbit round the player's car (recomp/runtime/photomode.cpp) and the track that is shown: app/orbit_guard.h between the two.
#include "app/orbit_guard.h"

#include <cmath>

#include "core/log.h"
#include "game/game.h"
#include "game/track.h"
#include "game/views.h"

namespace game {
namespace {

app::OrbitGuard g_guard;
const Track *g_round;                                   // what the guard was told: this track
core::Affine g_stands;                                  // and the car here

} // namespace
} // namespace game

void native_orbit_forget()
{
    game::g_guard.forget();
    game::g_round = nullptr;
}

// The game's angles: 65536 a turn, the turn from behind the car on and the other way round, a tilt below 0 is above the road.
void native_orbit_keep(u32 car, int turn, int &tilt, float &radius, bool tilted, bool zoomed)
{
    using namespace game;
    const Track *track = track_now();
    if (!track || !car) return;
    core::Affine stands = read_matrix(car + 144);       // the Car's BodyMatrix and GeometryPosition, as OrbitCarCameraMover::Update has them
    stands.origin = read_vec3(car + 80);
    if (track != g_round || !(stands == g_stands)) {
        g_guard.stand(track->ground, stands);
        g_round = track, g_stands = stands;
        core::log_info("photo: {} pieces of ground round the car", g_guard.faces());
    }
    g_guard.screen(view_place(1).aspect);
    constexpr float kStep = app::OrbitGuard::kAngleStep;
    const app::Orbit asked{core::kPi - static_cast<float>(turn & 0xffff) * kStep, static_cast<float>(-tilt) * kStep, radius};
    const app::Orbit kept = g_guard.keep(asked, tilted, zoomed);
    tilt = -static_cast<int>(std::lround(kept.tilt / kStep));
    radius = kept.radius;
}
