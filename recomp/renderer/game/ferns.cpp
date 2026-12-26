#include "game/ferns.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include "app/pressed_plants.h"
#include "core/log.h"

namespace game {
namespace {

constexpr u32 kKind = 0x38667ca7;                       // CS_BushA
constexpr u32 kSpawnerBytes = 8, kSpawnerSection = 4, kSpawnerNumber = 6, kMostSpawners = 8192, kSections = 300;         // SmokeableSpawner
constexpr u32 kSectionThings = 28, kSectionCount = 32, kThingBytes = 48, kThingFlags = 14, kThingPlace = 16;              // SceneryInstance
constexpr int kTaken = 0x10;                            // of its flags: a body has come of it
constexpr u32 kBodyInfo = 272, kBodySpawner = 296, kBodyObject = 1008, kBodyAwake = 1122;                                 // Smokeable
constexpr u32 kInfoLifetime = 176, kInfoLeaves[] = {208, 216};                                                            // SmokeableInfo: lists of emitters
constexpr u32 kEmitterPlace = 48, kEmitterSpeed = 112;
constexpr u32 kCarType = 12, kCarGround = 80, kCarVelocity = 112, kCarBody = 144, kTypeLength = 484, kTypeWidth = 488;
constexpr float kOfItsWidth = 0.33f;                    // a car that brushes the ends of the leaves does not press the plant

struct Plant {
    u32 thing = 0;                      // SceneryInstance
    std::uint32_t instance = world::kNone;              // the same in TrackScene::instances
    core::Affine place;
    core::Vec3 foot;
    float radius = 0;
    bool taken = false;                 // at the last step
    u32 body_moved = 0;                 // the step its body was there in
    float height = 1;                   // as it was drawn last
};
std::vector<Plant> g_plants;
std::vector<std::int32_t> g_plant_of;                   // by the spawner's number, -1: another thing's
app::PressedPlants g_pressed;
u32 g_info = 0, g_spawners = 0;                         // the plants' SmokeableInfo; the first SmokeableSpawner
u32 g_step = 1;
bool g_placed = false;                                  // they are known in the track

int plant_of(u32 body)
{
    if (!g_info || LW(body + kBodyInfo) != g_info) return -1;
    const u32 number = (LW(body + kBodySpawner) - g_spawners) / kSpawnerBytes;
    return number < g_plant_of.size() ? g_plant_of[number] : -1;
}

void begin_race()
{
    g_plants.clear();
    g_plant_of.clear();
    g_placed = false;
    g_info = call(fn::FindSmokeableInfo, {kKind});
    g_spawners = LW(var::pSmokeableSpawners);
    const u32 count = g_info && g_spawners ? std::min(LW(var::NumSmokeableSpawners), kMostSpawners) : 0;
    g_plant_of.assign(count, -1);
    for (u32 i = 0; i < count; ++i) {
        const u32 spawner = g_spawners + i * kSpawnerBytes, section = LH(spawner + kSpawnerSection) & 0xffff, number = LH(spawner + kSpawnerNumber) & 0xffff;
        if (LW(spawner) != kKind || section >= kSections) continue;
        const u32 header = LW(var::ScenerySectionHeaderTable + section * 4);
        if (!header || number >= LW(header + kSectionCount)) continue;
        g_plant_of[i] = static_cast<std::int32_t>(g_plants.size());
        g_plants.push_back({.thing = LW(header + kSectionThings) + number * kThingBytes});
    }
    g_pressed.stand_all(g_plants.size());
}

struct OnRoad {
    core::Affine pose;
    core::Vec3 velocity;
    float half_length = 2.3f, half_width = 0.95f;
};

std::size_t read_cars(std::array<OnRoad, 16> &cars)
{
    const u32 list = LW(var::pCurrentWorld);
    std::size_t count = 0;
    for (u32 car = list ? LW(list) : 0; car && car != list && count < cars.size(); car = LW(car)) {
        OnRoad &c = cars[count++];
        c.pose = {read_vec3(car + kCarBody), read_vec3(car + kCarBody + 16), read_vec3(car + kCarBody + 32), read_vec3(car + kCarGround)};
        c.velocity = read_vec3(car + kCarVelocity);
        if (const u32 type = LW(car + kCarType)) {
            c.half_length = std::clamp(read_float(type + kTypeLength), 2.0f, 16.0f) / 2;
            c.half_width = std::clamp(read_float(type + kTypeWidth), 1.0f, 4.0f) / 2;
        }
    }
    return count;
}

void write_row(u32 address, core::Vec3 v, float w) { memcpy(host(address), &v, 12), write_float(address + 12, w); }

// AcidEffectSystem::TriggerEmitter; below 0 the seconds are given at once, whatever the emitter's own state is.
void give_leaves(u32 emitter, float seconds)
{
    Ctx &c = *g_pc_ctx;
    const Ctx saved = c;
    c.r[4].d[0] = sx32(var::WorldEffects), c.r[5].d[0] = sx32(emitter), c.r[6].d[0] = 0;
    c.f[12].f = -seconds;
    c.r[29].d[0] -= 0x200;
    ps2_call(c, fn::TriggerEmitter);
    c = saved;
}

// What the game gives for the first car, for the later ones: leaves and splinters for as long as a body of it would have lived, and the rustle.
// By the speed as the authors' other bushes do it (FernShaker::Shake).
void rustle(const Plant &p, core::Vec3 velocity)
{
    const float strength = std::clamp((core::length(velocity) * 2.23f - 5) * 0.04f, 0.0f, 1.0f);
    if (strength <= 0) return;
    const float seconds = std::clamp(read_float(g_info + kInfoLifetime), 0.02f, 0.5f) * strength;
    for (const u32 which : kInfoLeaves) {
        const u32 list = g_info + which;
        int left = 16;
        for (u32 emitter = LW(list); emitter && emitter != list && left-- > 0; emitter = LW(emitter)) {
            const u32 at = emitter + kEmitterPlace;
            write_row(at, p.place.x, 0), write_row(at + 16, p.place.y, 0), write_row(at + 32, p.place.z, 0), write_row(at + 48, p.place.origin, 1);
            write_row(emitter + kEmitterSpeed, velocity, 0);
            give_leaves(emitter, seconds);
        }
    }
    call(fn::PlaySmokeable, {p.thing + kThingPlace, g_info});
}

// After the world's step. The first touch is the game's own and comes from the body; a plant it has made a body of has nothing for a second
// car to run into, so who drives over it from then on is found out here.
void look_under_cars()
{
    g_pressed.go_to(read_float(var::WorldTimeSeconds));
    std::array<OnRoad, 16> cars;
    std::size_t count = 0;
    bool read = false;
    for (std::size_t n = 0; n < g_plants.size(); ++n) {
        Plant &p = g_plants[n];
        const bool was = p.taken;
        p.taken = LH(p.thing + kThingFlags) & kTaken;
        if (!p.taken || !was || p.body_moved == g_step || p.instance == world::kNone) continue;
        if (!read) count = read_cars(cars), read = true;
        for (std::size_t i = 0; i < count; ++i)
            if (app::car_on_plant(cars[i].pose, cars[i].half_length, cars[i].half_width, p.foot, p.radius) && g_pressed.touch(n)) rustle(p, cars[i].velocity);
    }
    ++g_step;
}

core::Affine pressed(core::Affine place, float height)
{
    place.z = place.z * height;
    return place;
}

} // namespace

void ferns_body_moves(u32 body)
{
    const int n = plant_of(body);
    if (n < 0) return;
    g_plants[static_cast<std::size_t>(n)].body_moved = g_step;
    if (!LB(body + kBodyAwake)) return;                 // a car is near, no more
    g_pressed.go_to(read_float(var::WorldTimeSeconds));
    g_pressed.touch(static_cast<std::size_t>(n));
}

bool ferns_body(u32 world_object)
{
    const int n = plant_of(world_object - kBodyObject);
    return n >= 0 && track_now() && g_plants[static_cast<std::size_t>(n)].instance != world::kNone;
}

void ferns_hidden(const world::TrackScene &scene, std::span<const u32> flags_at, bool anew, std::vector<std::uint8_t> &hidden)
{
    if (anew || !g_placed) {
        g_placed = true;
        std::unordered_map<u32, std::uint32_t> known;
        for (std::uint32_t i = 0; i < flags_at.size(); ++i)
            if (flags_at[i]) known.emplace(flags_at[i], i);
        std::size_t found = 0;
        for (Plant &p : g_plants) {
            const auto at = known.find(p.thing + kThingFlags);
            p.instance = at == known.end() ? world::kNone : at->second;
            if (p.instance == world::kNone) continue;
            ++found;
            p.place = scene.instances[p.instance].current;
            const core::Aabb &box = scene.assets[scene.instances[p.instance].model].bounds;
            const core::Vec3 middle = box.center(), size = box.high - box.low;
            p.foot = p.place.point({middle.x, middle.y, 0});
            p.radius = kOfItsWidth * std::min(size.x * core::length(p.place.x), size.y * core::length(p.place.y));
        }
        if (!g_plants.empty()) core::log_info("{} of {} plants give way under cars", found, g_plants.size());
    }
    for (const Plant &p : g_plants)
        if (p.instance != world::kNone) hidden[p.instance] = 0;
}

void ferns_end(render::Frame &frame, const Track &track)
{
    if (g_plants.empty()) return;
    g_pressed.go_to(static_cast<float>(frame.scene_seconds));
    const bool goes_on = frame.previous_scene_seconds != frame.scene_seconds;           // not a pause, and not a leap to another time
    static std::vector<std::uint32_t> thing_of;         // by the scenery's number: its place among the frame's things
    thing_of.clear();
    for (std::size_t n = 0; n < g_plants.size(); ++n) {
        Plant &p = g_plants[n];
        if (p.instance == world::kNone) continue;
        const float height = LH(p.thing + kThingFlags) & kTaken ? g_pressed.height(n) : 1.0f, before = goes_on ? p.height : height;
        p.height = height;
        if (height == 1 && before == 1) continue;       // it stands: a thing of the scenery like the others
        world::Instance i = track.scene.instances[p.instance];
        i.previous = pressed(p.place, before), i.current = pressed(p.place, height);
        if (thing_of.empty()) thing_of.assign(track.scene.instances.size(), world::kNone);
        thing_of[p.instance] = static_cast<std::uint32_t>(frame.instances.size());
        frame.instances.push_back(i);
    }
    if (thing_of.empty()) return;
    for (render::View &view : frame.views)
        std::erase_if(view.scenery, [&](const render::VisibleInstance &seen) {
            const std::uint32_t thing = thing_of[seen.index];
            if (thing != world::kNone) view.instances.push_back({thing, seen.lod});
            return thing != world::kNone;
        });
}

} // namespace game

// The authors' own places for it, empty in the game: a race's world is made, and the end of each of its steps.
void HOOK_InitFernFlatteners__Fv(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    game::begin_race();
}

void HOOK_ServiceFernFlatteners__Fv(Ctx &c, void (*orig)(Ctx &))
{
    orig(c);
    game::look_under_cars();
}
