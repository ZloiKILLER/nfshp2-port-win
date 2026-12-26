// Extras, Alpha Cameras: two moments of a race seen from right by the car.
//
// After the finish: the seconds between the line and the table of results are seen from one of the eleven cameras that lie on the disc for
// them and that the game never puts on. Its code for them (PostRaceCameraCoordinator) is whole, nobody makes one.
//
// At the start: the 3 and the 2 of the countdown each have a camera of their own, the 1 is the usual view's. The game looks for them on the
// disc by the names COUNTDOWN_3 and COUNTDOWN_2 (CountdownCameraCoordinator) and finds nothing; the build A0.98 had them.
//
// The game's own camera goes on as it is: only the picture's Camera is written over after it, so nothing of the race knows, and the renderer
// is told of the cut by pc_drive_view. Which shot has room is settled before it begins (app/close_shots.h): the game would take any and pull
// it away from a wall when it is there.
#include "game/alpha_cameras.h"
#include "lan.h"
#include "game/race_rules.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <random>
#include <utility>
#include <vector>

#include "app/close_shots.h"

namespace game {
namespace {

constexpr u32 kPostRaceShots = 2316, kMostShots = 32;               // CameraLoader: how many, then where each is
constexpr u32 kEyePace = 36, kLookPace = 40, kEyes = 80, kLooks = 84, kCurves = 624;          // of a shot
constexpr float kPaceASecond = 25;                                  // the game's own factor
constexpr float kRaised = 0.7f;                                     // the game asks for the ground at a wrong place and adds this to every shot
constexpr u32 kLens = 13020;                                        // all of theirs: 71.5 degrees, 65536 a turn
constexpr float kSharp = 7.5f;                                      // metres of depth of field

constexpr u32 kMoverCamera = 24;                                    // CameraMover
constexpr u32 kCameraKey = 144, kCameraTarget = 112, kCameraSharpAt = 116, kCameraSharpDepth = 120, kCameraNear = 124, kCameraLens = 132;
constexpr u32 kCameraCut = 432, kCameraHides = 444, kCameraDash = 448;
constexpr u32 kPlayerCar = 4, kPlayerFinished = 0x50, kPlayerScene = 0x54;         // when, and for how long, in steps
constexpr u32 kCarType = 12, kCarRacing = 28, kCarMode = 32, kCarController = 40, kCarGround = 80, kCarVelocity = 112, kCarBody = 144;
constexpr u32 kTypeLength = 484, kTypeWidth = 488, kTypeHeight = 492;
constexpr u32 kRacingFinish = 18;                                   // RacingCar::FinishReason
constexpr u32 kFinished = 1, kKnockedOut = 3;
constexpr u32 kDrivesItself = 2;                                    // Car::TheControlMode with an AICarController
constexpr u32 kDrivingLocation = 504;                               // AICarController: the route, the point, the driving line
constexpr u32 kRoutes = 16, kRoutePoints = 16, kFirstPoint = 1064, kPointBytes = 112;                     // TrackRouteManager, TrackRoute
constexpr u32 kPointSign = 44, kPointLines = 48, kLines = 21, kSignBytes = 12;
constexpr u32 kGroundPieces = 16, kGroundCount = 20, kPieceBytes = 32;                                    // TopologyTree
constexpr u32 kTerrainBytes = 144, kTerrainPassable = 13, kTerrains = 33;

constexpr float kStepsASecond = 60;
constexpr float kLeast = 3;                                         // seconds: no shot is begun for less
constexpr float kSlows = 1.2f;                                      // metres a second a second: what the driver it is given to brakes with
constexpr float kFarthest = 560;                                    // metres: farther than anyone comes in those seconds
constexpr float kCarsFrom = 220;

constexpr u32 kRaceCountdown = 8, kRaceBeACop = 628;                // Race::StartCountdownTimeFrames, RaceParameters::BeACop
constexpr float kANumber = 0.9f;                                    // seconds: how long each number is shown
constexpr float kLate = 0.2f;                                       // seconds of it gone: a shot so short is not worth it
constexpr float kNearStart = 25;                                    // metres: what can be in the way of a car that stands
constexpr int kCountdownShots = 50;                                 // their numbers, past all of the finish's

struct Scene {
    u32 finished = 0;                                               // the step of the finish it is of
    int shot = -1;
    float next_look = 0;                                            // seconds left when a place is looked for again
    std::vector<app::CloseShot> shots;
    app::RoadLoop way;
    app::ShotSurroundings around;                                   // the walls and the ground of the whole way
    app::CloseCamera camera;
    float nearest = 1, highest = 0;                                 // for the log
};
Scene g_scene;

struct Start {
    u32 began = 0, number = 0;                                      // the step of the countdown it is of, and which number is shown
    int shot = -1;
    app::ShotSurroundings around;
    app::CloseCamera camera;
};
Start g_start;
u32 g_memory = 0;                                                   // of the game's: a matrix and three places

std::vector<app::CloseShot> read_shots()
{
    std::vector<app::CloseShot> shots;
    const u32 loader = var::TheCameraLoader + kPostRaceShots, count = std::min(LW(loader), kMostShots);
    for (u32 i = 0; i < count; ++i) {
        const u32 from = LW(loader + 4 + i * 4), eyes = from ? LW(from + kEyes) : 0, looks = from ? LW(from + kLooks) : 0;
        if (eyes < 2 || looks < 2 || eyes > 64 || looks > 64) continue;
        app::CloseShot s;
        s.eye_pace = read_float(from + kEyePace) * kPaceASecond, s.look_pace = read_float(from + kLookPace) * kPaceASecond;
        for (u32 k = 0; k < eyes; ++k) s.eye.push_back(read_vec3(from + kCurves + k * 16) + core::Vec3{0, 0, kRaised});
        const u32 look = from + kCurves + eyes * 32;                // the eye's leaning lies between, all of it 0
        for (u32 k = 0; k < looks; ++k) s.look.push_back(read_vec3(look + k * 16));
        shots.push_back(s);
    }
    const std::size_t own = shots.size();
    for (std::size_t i = 0; i < own; ++i) shots.push_back(app::mirrored(shots[i]));
    return shots;
}

app::ShotCar read_car(u32 car)
{
    app::ShotCar out;
    out.pose = {read_vec3(car + kCarBody), read_vec3(car + kCarBody + 16), read_vec3(car + kCarBody + 32), read_vec3(car + kCarGround)};
    out.speed = read_vec3(car + kCarVelocity);
    if (const u32 type = LW(car + kCarType)) {
        out.half_length = std::clamp(read_float(type + kTypeLength), 2.0f, 16.0f) / 2;
        out.half_width = std::clamp(read_float(type + kTypeWidth), 1.0f, 4.0f) / 2;
        out.height = std::clamp(read_float(type + kTypeHeight), 0.8f, 5.0f);
    }
    return out;
}

void read_other_cars(u32 own, core::Vec3 place, std::vector<app::ShotCar> &cars)
{
    cars.clear();
    const u32 list = LW(var::pCurrentWorld);
    if (!list) return;
    int left = 64;
    for (u32 car = LW(list); car && car != list && left-- > 0; car = LW(car))
        if (car != own && core::length(read_vec3(car + kCarGround) - place) < kCarsFrom) cars.push_back(read_car(car));
}

// The way the driver that has the car now will take: his route's driving line, on over the signposts as he goes by them.
app::RoadLoop read_way(u32 car)
{
    const u32 driver = LW(car + kCarMode) == kDrivesItself ? LW(car + kCarController) : 0, location = driver ? LW(driver + kDrivingLocation) : 0;
    u32 route = location ? LW(location) : 0, point = location ? LW(location + 4) : 0;
    if (!route || !point) return {};
    const u32 line = std::min(LW(location + 8), kLines - 1);
    const auto place_of = [line](u32 p) {
        const core::Vec2 ahead{read_float(p + 12), read_float(p + 16)};
        const float beside = static_cast<float>(static_cast<s16>(LH(p + kPointLines + line * 2))) / 256;         // to the right
        return core::Vec3{read_float(p) + ahead.y * beside, read_float(p + 4) - ahead.x * beside, read_float(p + 8)};
    };
    const auto number_of = [](u32 r, u32 p) { return (p - r - kFirstPoint) / kPointBytes; };
    if (point < route + kFirstPoint || number_of(route, point) >= LW(route + kRoutePoints)) return {};
    std::vector<core::Vec3> places;
    constexpr u32 kBehind = 4, kMostPoints = 240;
    point -= std::min(number_of(route, point), kBehind) * kPointBytes;
    // where the route begins here: straight back from it
    places.push_back(place_of(point) - core::Vec3{read_float(point + 12), read_float(point + 16), 0} * 40.0f);
    float gone = 0;
    for (u32 n = 0; n < kMostPoints && gone < kFarthest; ++n) {
        const core::Vec3 place = place_of(point);
        const float apart = core::length(place - places.back());
        if (apart > 1) places.push_back(place), gone += apart;
        const u32 sign_number = LB(point + kPointSign), signs = LW(var::SignpostArray);
        const u32 next = number_of(route, point) + 1;
        if (sign_number != 0xff && signs) {
            const u32 sign = signs + sign_number * kSignBytes, bits = LB(sign + 1), kind = bits & 7;
            const u32 to = LB(sign) < 100 ? LW(var::TheTrackRouteManager + kRoutes + LB(sign) * 4) : 0, at = LH(sign + 2);
            const bool taken = (bits & 8) == 0 && (kind == 0 || kind == 2);                                      // faster, or the only one
            if (taken && to && at < LW(to + kRoutePoints)) {
                route = to, point = to + kFirstPoint + at * kPointBytes;
                continue;
            }
        }
        if (next >= LW(route + kRoutePoints)) break;
        point += kPointBytes;
    }
    if (places.size() < 4) return {};
    return {std::move(places), false};
}

void read_walls(core::Vec3 place, float within, app::ShotSurroundings &around)
{
    around.walls.clear(), around.ground.clear();
    const u32 pieces = LW(var::TheTopologyTree + kGroundPieces), count = LW(var::TheTopologyTree + kGroundCount);
    if (!pieces || count > 200000) return;
    enum Bits : u32 { kEndlessUp = 1, kWall = 2, kFourTimesHigher = 4, kFromBelow = 8, kFourCorners = 16 };
    for (u32 n = 0; n < count; ++n) {
        const u32 piece = pieces + n * kPieceBytes, kind = LB(piece + 2), bits = LB(piece + 3);
        std::array<core::Vec3, 4> corner;
        const auto s = [piece](u32 at) { return static_cast<s16>(LH(piece + at)); };
        if (std::abs(s(8) / 8.0f - place.x) > within || std::abs(s(16) / 8.0f - place.y) > within) continue;
        if ((bits & kFromBelow) != 0 && (bits & kWall) == 0) continue;
        if (kind < kTerrains && LB(var::TerrainTypeInfoTable + kind * kTerrainBytes + kTerrainPassable)) continue;             // bushes, posts: the game's cameras go through
        for (u32 i = 0; i < 4; ++i) {
            const u32 up = (static_cast<u32>(s(24 + i * 2)) << 8) + (static_cast<u32>(s(4)) << 16);
            const float z = static_cast<float>(static_cast<s32>(up)) / 65536;
            corner[i] = {s(8 + i * 2) / 8.0f, s(16 + i * 2) / 8.0f, bits & kFourTimesHigher ? z * 4 : z};
        }
        for (std::size_t second = 1; second < (bits & kFourCorners ? 3u : 2u); ++second)
            around.add({corner[0], corner[second], corner[second + 1]}, (bits & kWall) != 0, (bits & kEndlessUp) != 0);
    }
}

void look_for_shot(const app::ShotCar &car, float left)
{
    static std::minstd_rand dice{std::random_device{}()};
    static int last = -1;                                           // not the same one twice running
    const auto roll = [&] { return std::uniform_real_distribution<float>(0, 1)(dice); };
    Scene &s = g_scene;
    for (int tries = 0; tries < 3; ++tries) {
        s.shot = app::choose_shot(s.shots, s.way, car, s.around, kSlows, left, roll());
        if (s.shot < 0 || s.shot != last) break;
    }
    if (s.shot < 0) return;
    last = s.shot;
    s.camera.begin(s.shots[static_cast<std::size_t>(s.shot)], car);
}

void put_camera(Ctx &c, u32 camera, const app::CloseCamera::View &view, bool cut)
{
    if (!g_memory) g_memory = pc_keep(128);
    if (!g_memory) return;
    const u32 eye = g_memory + 64, look = eye + 16, up = look + 16;
    const auto put = [](u32 at, core::Vec3 v) { write_float(at, v.x), write_float(at + 4, v.y), write_float(at + 8, v.z), write_float(at + 12, 1); };
    put(eye, view.eye), put(look, view.look), put(up, {0, 0, 1});
    call(fn::eCreateLookAtMatrix, {g_memory, eye, look, up});
    const float away = core::length(view.look - view.eye);
    write_float(camera + kCameraTarget, away), write_float(camera + kCameraSharpAt, std::max(2.0f, away)), write_float(camera + kCameraSharpDepth, kSharp);
    write_float(camera + kCameraNear, 0.5f);
    SH(camera + kCameraLens, static_cast<u16>(kLens));
    SW(camera + kCameraHides, 0), SW(camera + kCameraDash, 0);
    if (cut) SW(camera + kCameraCut, 1);
    const Ctx saved = c;
    c.r[4].d[0] = camera, c.r[5].d[0] = g_memory;
    c.f[12].f = read_float(var::RealTimeElapsed);
    c.r[29].d[0] -= 0x200;
    ps2_call(c, fn::SetCameraMatrix);
    c = saved;
}

void tell_end()
{
    if (g_scene.shot >= 0 && g_hle_log)
        fprintf(g_hle_log, "alpha cameras: the shot is over; nearest to the car %.2f of its way, raised by %.2f m at the most\n", g_scene.nearest, g_scene.highest);
    g_scene = {};
}

bool one_player_race()                                              // seen for the first time: not a demo, not a replay
{
    return g_cfg.alpha_cameras && !lan_race() && in_race() && !in_demo() && LW(var::TheRaceParameters + kRacePlayers) == 1 && !pc_replay_playing();
}

bool after_finish(u32 player, u32 car)
{
    if (!one_player_race() || !player || !car || !LW(player + kPlayerFinished)) return false;
    const u32 racing = LW(car + kCarRacing), how = racing ? LH(racing + kRacingFinish) : 0;
    return how == kFinished || how == kKnockedOut;
}

u32 countdown_number()                                              // 3 or 2; 0 for all else
{
    const u32 race = LW(var::pCurrentRace);
    if (!race || !one_player_race() || LW(var::TheRaceParameters + kRaceBeACop)) return 0;
    const u32 number = call(fn::GetCountdownNumberToDisplay, {race});
    return number == 3 || number == 2 ? number : 0;
}

// Low by the front wheel for the 3, over the tail for the 2, each still; or from the car's other side when something stands there.
void look_for_start_shot(const app::ShotCar &car)
{
    const auto still = [](core::Vec3 eye, core::Vec3 look) {
        eye.z += kRaised;
        return app::CloseShot{{eye, eye}, {look, look}, 0, 0};
    };
    const app::CloseShot shot = g_start.number == 3 ? still({3.6695f, -1.4541f, 0.9957f}, {1.5315f, -0.3414f, 0.4656f})
                                                    : still({-3.1734f, 2.6284f, 1.8061f}, {-0.6632f, 0.2397f, 0.2527f});
    for (const app::CloseShot &side : {shot, app::mirrored(shot)}) {
        if (app::choose_shot({&side, 1}, {}, car, g_start.around, 0, kANumber, 0) < 0) continue;
        g_start.shot = kCountdownShots + static_cast<int>(3 - g_start.number);
        g_start.camera.begin(side, car);
        return;
    }
}

int countdown_shot(Ctx &c, u32 mover, u32 car, const u8 *key)
{
    Start &s = g_start;
    const u32 number = car ? countdown_number() : 0;
    if (!number) {
        if (s.number) s = {};
        return -1;
    }
    if (LW(var::StopUpdating)) return s.shot;                       // Photo Mode holds the camera
    const u32 camera = LW(mover + kMoverCamera), began = LW(LW(var::pCurrentRace) + kRaceCountdown);
    const app::ShotCar me = read_car(car);
    const bool begins = s.number != number || s.began != began;
    if (begins) {
        if (!s.number || s.began != began) read_walls(me.pose.origin, kNearStart, s.around);
        s.began = began, s.number = number, s.shot = -1;
    }
    read_other_cars(car, me.pose.origin, s.around.cars);
    if (begins) {
        const float gone = static_cast<float>(LW(var::WorldTimeFrames) - began) / kStepsASecond - static_cast<float>(3 - number) * kANumber;
        if (gone < kLate && me.pose.z.z > 0.5f) look_for_start_shot(me);
        if (g_hle_log)
            fprintf(g_hle_log, "alpha cameras: the countdown's %u %s, %zu walls, %zu cars\n", number, s.shot < 0 ? "has no room or came late" : "is shown",
                    s.around.walls.size(), s.around.cars.size());
    }
    if (s.shot < 0) return -1;
    if (!begins) memcpy(host(camera), key, kCameraKey);             // as below
    put_camera(c, camera, s.camera.step({}, me, s.around, 0, read_float(var::WorldTimeElapsed)), begins);
    return s.shot;
}

} // namespace

// Before and after the drive camera's own step. `player`'s picture is taken over: which shot it is, or -1.
void alpha_cameras_before(u32 mover, u32 player, u8 *key)
{
    if (!mover || !player || (g_scene.shot < 0 && g_start.shot < 0)) return;
    const u32 camera = LW(mover + kMoverCamera);
    memcpy(key, host(camera), kCameraKey);
    // The usual camera has the picture back in this very step: its leap is a cut, not a speed for the sounds and effects. It never sets
    // the sharpness, so a shot's would stay for the whole race: taken away as the game's own cameras do when they are done.
    const bool over = g_start.shot >= 0 ? countdown_number() != g_start.number : !after_finish(player, LW(player + kPlayerCar));
    if (over) SW(camera + kCameraCut, 1), write_float(camera + kCameraSharpAt, 0), write_float(camera + kCameraSharpDepth, 0);
}

int alpha_cameras_after(Ctx &c, u32 mover, u32 player, const u8 *key)
{
    const u32 car = player ? LW(player + kPlayerCar) : 0;
    if (!mover) return -1;
    if (const int shot = countdown_shot(c, mover, car, key); shot >= 0) return shot;
    if (!after_finish(player, car)) {
        if (g_scene.finished) tell_end();
        return -1;
    }
    if (LW(var::StopUpdating)) return g_scene.shot;                 // Photo Mode holds the camera
    Scene &s = g_scene;
    const u32 camera = LW(mover + kMoverCamera), finished = LW(player + kPlayerFinished);
    const float left = static_cast<float>(static_cast<s32>(finished + LW(player + kPlayerScene) - LW(var::WorldTimeFrames))) / kStepsASecond;
    app::ShotCar me = read_car(car);
    if (s.finished != finished) {
        if (s.finished) tell_end();
        s.finished = finished;
        s.shots = read_shots();
        read_walls(me.pose.origin, kFarthest, s.around);
        s.next_look = left;
        driver_after_finish(car);
    }
    const bool begins = s.shot < 0;
    if (begins) {
        constexpr float kAgain = 0.25f;
        constexpr float kKnowsTheWay = 0.3f;                        // the driver it is given to may take some steps to find his route
        if (left < kLeast || left > s.next_look || me.pose.z.z < 0.5f) return -1;          // too late, not yet, or on its roof
        s.way = read_way(car);
        if (s.way.empty() && static_cast<float>(LW(var::WorldTimeFrames) - finished) < kKnowsTheWay * kStepsASecond) return -1;
        s.next_look = left - kAgain;
    }
    read_other_cars(car, me.pose.origin, s.around.cars);
    if (begins) {
        look_for_shot(me, left);
        if (g_hle_log)
            fprintf(g_hle_log, "alpha cameras: %d of %zu shots at %.0f km/h, %zu walls, %zu cars, %s\n", s.shot, s.shots.size(), core::length(me.speed) * 3.6f,
                    s.around.walls.size(), s.around.cars.size(), s.way.empty() ? "no way known" : "by the way ahead");
        if (s.shot < 0) return -1;
    } else {
        memcpy(host(camera), key, kCameraKey);                      // the last step's, for the speeds that sounds and effects go by
    }
    const app::CloseCamera::View view = s.camera.step(s.way, me, s.around, kSlows, read_float(var::WorldTimeElapsed));
    s.nearest = std::min(s.nearest, s.camera.reach()), s.highest = std::max(s.highest, s.camera.lift());
    put_camera(c, camera, view, begins);
    return s.shot;
}

} // namespace game
