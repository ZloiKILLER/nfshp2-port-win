#include "game/objects.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <unordered_map>

#include "app/car_shade.h"
#include "app/last_places.h"
#include "app/light_rules.h"
#include "game/ferns.h"
#include "game/lamps.h"
#include "game/lamps_on.h"
#include "game/models.h"
#include "game/old_file.h"
#include "game/pictures.h"
#include "game/track.h"
#include "game/views.h"
#include "phase.h"

u32 hot_classify_aabb_host(const float lo[3], const float hi[3], const float matrix[16]);       // runtime/hot_math.cpp, both
extern bool (*g_box_outside)(const float lo[3], const float hi[3], const float matrix[16]);

namespace game {
namespace {

constexpr u32 kWheels = 160, kBlurs = kWheels + 144, kWheelsEnd = kBlurs + 48;          // CarRenderInfo: Tires[3][2], TireBlur[2], 24 bytes each
constexpr u32 kSideMirrors = 448, kSideMirrorsEnd = kSideMirrors + 48;                  // SideMirrors[2]

struct Drawn {
    std::uint64_t id = 0, owner = 0;
    Shape *shape = nullptr;
    Shown look;
    core::Affine previous, current;
    float previous_spin = 0, spin = 0, alpha = 1;
    world::InstanceFlags flags;
    bool side_mirror = false;
    std::uint32_t light = world::kNone, first_bone = world::kNone;
};
struct Seen {
    std::uint32_t drawn = 0;
    int view = 0;
};

std::vector<Drawn> g_drawn;
std::vector<Seen> g_seen;
std::unordered_map<std::uint64_t, std::uint32_t> g_drawn_of;            // this frame's, by id
std::vector<world::LightRig> g_rigs;
std::unordered_map<u32, std::uint32_t> g_rig_of;        // by the light context's address
std::vector<world::BonePose> g_bones;
std::vector<DrawnCar> g_cars;

// Where each thing was: by who it belongs to and which shape it has.
std::unordered_map<std::uint64_t, app::KindPlaces> g_places;
app::CarPlaces g_car_places;                            // by CarRenderInfo; its dashboard, which shakes on its own, by the next number
std::vector<core::Affine> g_old_bones;
std::unordered_map<std::uint64_t, std::pair<std::uint32_t, std::uint32_t>> g_old_bones_of, g_bones_of;
std::uint64_t g_next_id = 1;

u32 g_car, g_model;                                     // the ones being drawn
app::CarPlaces::Place g_at;                             // that car's
struct {
    u32 step = ~0u;
    int view = 0;
    core::Affine way;
} g_car_done;                                           // the car drawn last
bool g_dashboard, g_plain_asked, g_size_asked = true, g_by_size;
std::vector<u32> g_cars_before;                         // of the last frame: CarRenderInfo

std::uint64_t mixed(std::uint64_t a, std::uint64_t b)
{
    std::uint64_t h = (a ^ b * 0x9e3779b97f4a7c15u) * 0xff51afd7ed558ccdu;
    return h ^ h >> 33;
}

core::Affine inverse_of(const core::Affine &a)          // of any placement that has a volume
{
    const float d = core::determinant(a);
    if (std::abs(d) < 1e-12f) return {};
    const core::Vec3 rx = core::cross(a.y, a.z) * (1 / d), ry = core::cross(a.z, a.x) * (1 / d), rz = core::cross(a.x, a.y) * (1 / d);
    core::Affine i{{rx.x, ry.x, rz.x}, {rx.y, ry.y, rz.y}, {rx.z, ry.z, rz.z}, {}};
    i.origin = i.direction(a.origin) * -1.0f;
    return i;
}

// A wheel's placement parted into where it stands and how far it has turned about its axle (its y).
void part_spin(core::Affine &local, float &spin)
{
    const core::Vec3 axle = core::normalize(local.y);
    core::Vec3 ahead = core::cross(axle, core::Vec3{0, 0, 1});
    if (core::length(ahead) < 0.1f) return;
    ahead = core::normalize(ahead);
    const float hand = core::determinant(local) < 0 ? -1.0f : 1.0f, sx = core::length(local.x), sz = core::length(local.z);
    const core::Vec3 down = core::cross(ahead, axle);
    // x = ahead cos - z sin for a turn about y (core::rotation_y)
    const core::Affine still{ahead * sx, local.y, down * (sz * hand), local.origin};
    const float along = core::dot(local.x, ahead) / sx, aside = core::dot(local.x, down * hand) / sx;
    const core::Affine quarter = core::rotation_y(core::kPi / 2);
    spin = std::atan2(aside * (quarter.x.z < 0 ? -1.0f : 1.0f), along);
    local = still;
}

float round_turns(float angle) { return angle - 2 * core::kPi * std::floor(angle / (2 * core::kPi) + 0.5f); }

void place(Drawn &d, u32 model, u32 solid, const core::Affine &at, bool wheel)
{
    d.current = d.previous = at;
    core::Affine local = g_car ? inverse_of(g_at.current) * at : at;
    if (g_car && wheel) {
        part_spin(local, d.spin);
        d.current = g_at.current * local;
        d.previous_spin = d.spin;
    }
    const bool car_jumped = g_car && g_at.jumped;
    app::KindPlaces &kind = g_places[mixed(mixed(g_car, solid), static_cast<std::uint64_t>(g_at.slot) << 1 | std::uint64_t{g_dashboard})];
    if (app::KindPlaces::Place *const known = kind.find(model, local.origin, g_frame_no)) {
        const u32 steps = g_frame_no - known->step;
        const app::Before before = app::place_before(known->at, steps, d.current);
        d.id = known->id;
        if (car_jumped || before.jumped) d.flags.set(world::InstanceFlag::jumped, true), d.previous = d.current;
        else d.previous = before.place;
        if (wheel) {                                    // the way a wheel has turned: as far as the car went, to the nearest turn that fits
            const core::Vec3 went = (d.current.origin - d.previous.origin) * static_cast<float>(steps);
            const float radius = d.shape ? std::max((d.shape->high.z - d.shape->low.z) / 2, 0.15f) : 0.33f;
            const core::Vec3 ahead = core::normalize(d.current.x);
            const float expected = core::dot(went, ahead) / radius * (core::rotation_y(1).x.z < 0 ? 1.0f : -1.0f);
            const float turned = expected + round_turns(round_turns(d.spin - known->spin) - expected);
            d.previous_spin = d.spin - turned / static_cast<float>(steps);
        }
        known->at = d.current, known->local = local, known->spin = d.spin, known->step = g_frame_no;
        return;
    }
    d.id = g_next_id++;
    if (car_jumped) d.flags.set(world::InstanceFlag::jumped, true);
    else if (g_car) d.previous = g_at.previous * local;
    kind.add({d.id, model, d.current, local, d.spin, g_frame_no, false});
}

std::uint64_t owner_of(u32 car, int slot) { return slot == 0 ? car : mixed(car, static_cast<std::uint64_t>(slot)); }

std::uint32_t bones_of(std::uint64_t id, u32 matrices, u32 count)
{
    const std::uint32_t first = static_cast<std::uint32_t>(g_bones.size());
    const auto old = g_old_bones_of.find(id);
    for (u32 i = 0; i < count; ++i) {
        const core::Affine now = read_matrix(matrices + i * 64);
        const bool known = old != g_old_bones_of.end() && old->second.second == count;
        g_bones.push_back({known ? g_old_bones[old->second.first + i] : now, now});
    }
    g_bones_of[id] = {first, count};
    return first;
}

// An eLightContext of a thing that stands at `place`, in the world's directions.
std::uint32_t add_rig(u32 light, const core::Affine &place)
{
    float colours[16], directions[16];
    read_floats(light, colours, 16);
    read_floats(light + 64, directions, 16);
    const core::Affine turned = core::turn_of(place);   // the directions are the light's, turned back by the placement and made 1 long
    world::LightRig rig;
    for (int i = 0; i < 3; ++i) {
        const float *colour = colours + i * 4;
        rig.lights[static_cast<size_t>(i)].colour = {colour[0] / 128, colour[1] / 128, colour[2] / 128};
        // the game leaves the direction of a lamp that is not there unwritten; the sun's is always there, and gloss goes by it
        if (i > 0 && colour[0] == 0 && colour[1] == 0 && colour[2] == 0) rig.lights[static_cast<size_t>(i)].direction = {0, 0, 0};
        else rig.lights[static_cast<size_t>(i)].direction = core::normalize(turned.direction({directions[i], directions[4 + i], directions[8 + i]}));
    }
    rig.ambient = {colours[12] / 128, colours[13] / 128, colours[14] / 128};
    rig.sunlight = read_float(light + 212);             // SunlightIntensity
    g_rigs.push_back(rig);
    return static_cast<std::uint32_t>(g_rigs.size()) - 1;
}

core::Affine way_back() { return g_at.jumped ? core::Affine{} : g_at.previous * inverse_of(g_at.current); }

DrawnCar *car_drawn(u32 info, int slot)
{
    const auto at = std::find_if(g_cars.begin(), g_cars.end(), [&](const DrawnCar &d) { return d.info == info && d.slot == slot; });
    return at == g_cars.end() ? nullptr : &*at;
}

void draw(u32 model, const core::Affine &at, u32 light, u32 flags, u32 blend)
{
    const u32 solid = LW(model + 12);
    if (!solid || g_drawing.stage == Stage::none) return;
    if (LW(model + 16)) call(fn::ApplyReplacementTextureTable, {model});
    ShapeWish wish;
    wish.sky = g_drawing.stage == Stage::sky;
    wish.with_bones = blend != 0;
    wish.showroom = LW(var::CurrentGameFlowState) == 3 ? Showroom::yes : Showroom::no;
    if (!LW(var::EnableEnvMap) || (flags & 1)) wish.without = 0x100;
    if (flags & 2) wish.without |= 0x80;
    if (!light) wish.without |= 0x1c0;
    wish.see_through = !(flags & 16), wish.plain = !(flags & 8);
    const u32 player_car = pc_player_car();
    wish.mirrors = g_car && !g_dashboard && g_drawing.view_id == 1 && g_cfg.side_mirrors && g_cfg.reflections && player_car && LW(g_car) == player_car &&
                   !pc_two_player_race() && view_place(kMirrorView).drawn;
    Drawn d;
    d.look = {};
    d.shape = shape_of(solid, wish, d.look);
    if (!d.shape) return;

    // the same thing in another view of this frame is the same instance
    const std::uint64_t key = mixed(mixed(mixed(reinterpret_cast<std::uintptr_t>(d.shape), g_car), std::bit_cast<std::uint32_t>(at.origin.x)),
                                    static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(at.origin.y)) << 32 | std::bit_cast<std::uint32_t>(at.origin.z));
    const std::uint64_t turned = mixed(key, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(at.x.x)) << 32 | std::bit_cast<std::uint32_t>(at.x.z));
    const auto known = g_drawn_of.find(turned);
    if (known != g_drawn_of.end()) {
        const bool here = std::any_of(g_seen.begin(), g_seen.end(), [&](const Seen &s) { return s.drawn == known->second && s.view == g_drawing.view_id; });
        if (!here) g_seen.push_back({known->second, g_drawing.view_id});
        return;
    }
    const bool wheel = g_car && !g_dashboard && model >= g_car + kWheels && model < g_car + kWheelsEnd, blurred = wheel && model >= g_car + kBlurs;
    place(d, model, solid, at, wheel);
    d.owner = g_car ? owner_of(g_car, g_at.slot) : d.id;
    d.side_mirror = g_car && !g_dashboard && model >= g_car + kSideMirrors && model < g_car + kSideMirrorsEnd;
    if (g_car) {
        d.flags.set(world::InstanceFlag::car).set(world::InstanceFlag::no_ao);
        if (g_dashboard) d.flags.set(world::InstanceFlag::cockpit);
        else if (!d.shape->on_bones && !blurred) d.flags.set(world::InstanceFlag::casts_shadow);
    } else if (wish.showroom == Showroom::yes && (g_drawing.stage == Stage::menu_cars || g_drawing.stage == Stage::cars)) {
        d.flags.set(world::InstanceFlag::no_ao);        // the cover over a car that is locked: it stands for the car (render::Frame::round_quads)
    }
    // The showroom's floor lies at z 0, and the image in it is a second car, upside down.
    if (wish.showroom == Showroom::yes && (g_car ? g_at.current : d.current).z.z < 0) d.flags.set(world::InstanceFlag::under_floor);
    if (light) {
        d.light = light_rig_of(light);
        if (d.light == world::kNone) d.light = add_rig(light, at);          // the game copied it (the wheels' blur)
        d.alpha = read_float(light + 60) / 128;         // a turning wheel's blur comes in with its speed
    }
    if (blend)
        if (const u32 bones = LW(solid + 160); bones && bones < 256) d.first_bone = bones_of(d.id, blend, bones);
    const std::uint32_t number = static_cast<std::uint32_t>(g_drawn.size());
    g_drawn_of.emplace(turned, number);
    g_drawn.push_back(std::move(d));
    g_seen.push_back({number, g_drawing.view_id});
}

// The game draws a car if its box is in the picture as its step sees it. A car just outside may still throw its shadow into the picture, and
// the pictures between two steps are seen from between their cameras: it counts as seen when it is that near.
bool just_outside(const float low[3], const float high[3], const float matrix[16])
{
    constexpr float kTurn = 0.06f;                      // how far a camera turns in a step at most, of the distance
    const DrawnCar *const car = car_drawn(g_car, g_at.slot);
    if (!car) return false;
    const core::Aabb box{car->low, car->high};
    float by = kTurn * core::length(car->current.origin - view_place(g_drawing.view_id).current.position);
    if (g_cfg.shadows != 0) by = std::max(by, app::shadow_reach(box));
    by /= std::max(read_float(var::CarScaleMatrix), 0.01f);
    const float wide_low[3] = {low[0] - by, low[1] - by, low[2] - by}, wide_high[3] = {high[0] + by, high[1] + by, high[2]};
    return hot_classify_aabb_host(wide_low, wide_high, matrix) != 0;
}

// The same for a thing of the world (the helicopter, what a car has knocked over, a bush that shakes): a picture between two steps may still
// have it when the camera of the step has turned from it or gone past.
u32 g_world_object;                                     // the WorldObject that is being drawn
bool object_just_outside(const float low[3], const float high[3], const float matrix[16])
{
    constexpr u32 kPlace = 80;
    constexpr float kTurn = 0.06f;                      // as a car's
    const ViewPlace &eye = view_place(g_drawing.view_id);
    if (eye.cut) return false;
    const float by = kTurn * core::length(read_vec3(g_world_object + kPlace) - eye.current.position) + core::length(eye.current.position - eye.previous.position);
    const float wide_low[3] = {low[0] - by, low[1] - by, low[2] - by}, wide_high[3] = {high[0] + by, high[1] + by, high[2] + by};
    return hot_classify_aabb_host(wide_low, wide_high, matrix) != 0;
}

// The camera is in the car, another one's as a rule, which was run into: the game leaves the car out then (CarRenderInfo::Render), but asked
// that of the first player's view alone.
bool eye_in(const DrawnCar &car, u32 view)
{
    constexpr float kNear = 4, kAbove = 0.5f;           // metres
    const u32 camera = LW(view + 56);
    if (!camera) return false;
    const core::Vec3 eye = read_vec3(camera + 64);
    if (core::length(eye - car.current.origin) >= kNear) return false;
    const core::Vec3 at = core::inverse(car.current).point(eye) + core::Vec3{0, 0, kAbove};
    return at.x > car.low.x && at.y > car.low.y && at.z > car.low.z && at.x < car.high.x && at.y < car.high.y && at.z < car.high.z;
}

// The first player looks out of a car (Extras, Cockpit View), or back from there. Two players have no such view.
bool from_the_cockpit()
{
    if (LW(var::CurrentGameFlowState) != 6 || LW(var::NumPlayers) == 0) return false;
    const u32 player = LW(var::pPlayersByIndex);
    return player && call(fn::IsCameraPOVInCar, {player}) != 0;
}

} // namespace

void objects_begin()
{
    g_cars_before.clear();
    for (const DrawnCar &d : g_cars) g_cars_before.push_back(d.info);
    g_drawn.clear(), g_seen.clear(), g_drawn_of.clear(), g_rigs.clear(), g_rig_of.clear(), g_cars.clear();
    g_old_bones.clear();
    for (const world::BonePose &b : g_bones) g_old_bones.push_back(b.current);
    g_bones.clear();
    std::swap(g_old_bones_of, g_bones_of);
    g_bones_of.clear();
    if (g_frame_no % 600 == 0) {
        std::erase_if(g_places, [](auto &p) { return p.second.empty_at(g_frame_no); });
        g_car_places.forget_old(g_frame_no);
    }
}

void objects_end(render::Frame &frame, std::vector<render::VisibleInstance> (&views)[kViewCount])
{
    frame.light_rigs = g_rigs;
    frame.bones = g_bones;
    std::vector<std::uint32_t> place(g_drawn.size(), world::kNone);
    const bool mirrors_shade = g_cfg.shadows == 2 && !from_the_cockpit();                   // Very High; the cockpit's view has none of it
    for (std::size_t n = 0; n < g_drawn.size(); ++n) {
        const Drawn &d = g_drawn[n];
        if (!d.shape->library.valid()) continue;        // its library could not be made: it is in the log
        world::Instance i;
        i.id = d.id, i.owner = d.owner;
        i.library = d.shape->library, i.model = d.shape->model;
        if (!d.shape->on_bones) i.dynamic_mesh = d.shape->dynamic;
        i.previous = d.previous, i.current = d.current;
        i.previous_spin = d.previous_spin, i.current_spin = d.spin;
        i.tint.w = d.alpha;
        i.flags = d.flags;
        i.light = d.light;
        i.first_bone = d.first_bone;
        i.look = static_cast<std::uint32_t>(frame.looks.size());
        world::InstanceLook &look = frame.looks.emplace_back();
        for (std::size_t s = 0; s < look.textures.size(); ++s) look.textures[s] = ref_of(d.look[s]);
        place[n] = static_cast<std::uint32_t>(frame.instances.size());
        if (mirrors_shade && d.side_mirror) frame.side_mirrors.push_back({place[n], {d.shape->low, d.shape->high}});
        frame.instances.push_back(std::move(i));
    }
    for (const Seen &s : g_seen)
        if (place[s.drawn] != world::kNone && s.view >= 0 && s.view < kViewCount) views[s.view].push_back({place[s.drawn], 0});
}

const std::vector<DrawnCar> &objects_cars() { return g_cars; }
u32 objects_car_now() { return g_car; }

core::Affine objects_car_way()
{
    if (g_car) return way_back();
    const bool just_done = g_drawing.stage == Stage::cars && g_car_done.step == g_frame_no && g_car_done.view == g_drawing.view_id;
    return just_done ? g_car_done.way : core::Affine{};
}

void objects_car_patch(u32 info, float strength, std::span<const core::Vec3> corners)
{
    (void)picture_of(info);                             // on the card by the frame's end
    if (DrawnCar *const d = car_drawn(g_car, g_at.slot)) {
        d->patch = info, d->shade = strength;
        d->corners.insert(d->corners.end(), corners.begin(), corners.end());
    }
}

// The views in which the game does not show a car: those of a ticket's or an arrest's scene, for all the cars but its own two.
static std::uint8_t hidden_in(u32 info)
{
    constexpr u32 kVisibleViewBits = 1300;
    const u32 car = LW(var::CurrentGameFlowState) == 6 ? LW(info) : 0;
    if (!car) return 0;
    std::uint8_t hidden = 0;
    for (int id = 1; id <= kMirrorView; ++id)
        if (!(LW(car + kVisibleViewBits) >> id & 1)) hidden |= view_bit(id);
    return hidden;
}

void objects_shadows(render::Frame &frame)
{
    const Track *track = track_now();
    for (const DrawnCar &d : g_cars) {
        const std::uint8_t views = static_cast<std::uint8_t>((g_car_places.at_several(d.info, g_frame_no) ? d.views : render::kEveryView) & ~hidden_in(d.info));
        const core::Affine to_car = inverse_of(d.current);
        const auto laid = d.patch ? app::lay_shade(d.current, d.corners) : std::nullopt;
        if (track && g_cfg.shadows != 0) {
            render::Shadow s;
            s.owner = d.owner;
            s.previous = d.previous, s.current = d.current;
            s.bounds = {d.low - core::Vec3{0.1f, 0.1f, 0.1f}, d.high + core::Vec3{0.1f, 0.1f, 0.1f}};
            if (laid) s.bounds.low.z = std::min(s.bounds.low.z, to_car.point(laid->place.origin).z);
            s.views = views;
            if (g_cfg.shadows == 4) s.views &= static_cast<std::uint8_t>(~view_bit(kMirrorView));                 // Optimized: the plain shade alone in the mirror
            s.light = app::shadow_light(track->scene, d.current.origin);
            s.reach = app::shadow_reach(s.bounds);
            world::LightRig sun;
            sun.sunlight = d.sunlight;
            s.strength = app::shadow_strength(sun).cast;
            if (g_cfg.shadows == 2) tunnel_over_car(*track, d.info, d.slot, d.sunlight, s);
            if (s.strength > 0 || s.lamp_count > 0) frame.shadows.push_back(s);
        }
        if (!laid) continue;
        render::GroundShade g;
        g.previous = d.previous * to_car * laid->place, g.current = laid->place;
        g.box = laid->box;
        g.views = views;
        g.texture = ref_of(picture_of(d.patch));
        g.strength = d.shade;
        if (g.texture.valid()) frame.ground_shades.push_back(g);
    }
}

bool objects_player_car_drawn()
{
    const u32 car = pc_player_car();
    return car && std::any_of(g_cars_before.begin(), g_cars_before.end(), [car](u32 info) { return LW(info) == car; });
}

std::uint32_t light_rig_of(u32 light_context)
{
    const auto at = g_rig_of.find(light_context);
    return at == g_rig_of.end() ? world::kNone : at->second;
}

} // namespace game

using namespace game;

// The light on one thing, worked out by the game: kept in the world's directions while it says where the thing stands.
void HOOK_elSetupLightContext__FP13eLightContextP8bMatrix4T1P8bVector4P5eView(Ctx &c, void (*orig)(Ctx &))
{
    const u32 light = c.r[4].w[0], at = c.r[5].w[0];
    orig(c);
    if (!light) return;
    g_rig_of[light] = add_rig(light, at ? read_matrix(at) : core::Affine{});
}

void HOOK_Render__6eModelP8bMatrix4P13eLightContextUi(Ctx &c, void (*)(Ctx &))
{
    const u32 model = c.r[4].w[0], light = c.r[6].w[0];
    u32 at = c.r[5].w[0], flags = c.r[7].w[0];
    const u32 solid = model ? LW(model + 12) : 0;
    if (!solid) return;
    // Object Detail at its most: a small car keeps its reflection too
    if (g_car && !g_dashboard && !g_plain_asked && g_cfg.max_detail && !g_by_size) flags &= ~1u;
    if (LW(solid + 168) && LH(model + 22)) at = call(fn::SetupRigidAnimation, {model, at});
    if (LW(solid + 44)) call(fn::SetupVertexAnimation, {model});
    const u32 was = g_model;
    g_model = model;
    draw(model, read_matrix(at), light, flags, 0);
    g_model = was;
}

// From eAnimation::Render: a person, posed.
void HOOK_RenderStrips__6eModelP8bMatrix4P13eLightContextUiT1(Ctx &c, void (*)(Ctx &))
{
    const u32 model = c.r[4].w[0], at = c.r[5].w[0];
    if (model && at) draw(model, read_matrix(at), c.r[6].w[0], c.r[7].w[0], c.r[8].w[0]);
    c.r[2].d[0] = 1;
}

void HOOK_DetermineVisibleStrips__6eModelPC8bMatrix4ii(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 1; }

void HOOK_Render__13CarRenderInfoP5eViewPC8bVector3PC8bMatrix4P8bMatrix4T4Uii(Ctx &c, void (*orig)(Ctx &))
{
    const u32 was = g_car, info = c.r[4].w[0], position = c.r[6].w[0], turned = c.r[7].w[0];
    const bool was_plain = g_plain_asked;
    const app::CarPlaces::Place was_at = g_at;
    if (!info || !position || !turned) return orig(c);
    g_car = info;
    g_plain_asked = (c.r[10].w[0] & 1) != 0;
    core::Affine now = read_matrix(turned);
    now.origin = read_vec3(position);
    g_at = g_car_places.drawn(info, now, g_frame_no);
    DrawnCar *of_car = car_drawn(info, g_at.slot);
    if (!of_car) {
        of_car = &g_cars.emplace_back();
        of_car->info = info, of_car->slot = g_at.slot;
        of_car->previous = g_at.previous, of_car->current = now;
        const core::Vec3 size{read_float(var::CarScaleMatrix), read_float(var::CarScaleMatrix + 20), read_float(var::CarScaleMatrix + 40)};       // a cheat: small cars
        of_car->low = read_vec3(info + 16) * size, of_car->high = read_vec3(info + 32) * size;
        of_car->owner = owner_of(info, g_at.slot);
    }
    of_car->views |= view_bit(g_drawing.view_id);
    const std::size_t rigs = g_rigs.size();
    const bool was_by_size = g_by_size;
    // Reflections: Optimized. The mirror and the pictures round the car take the models by their size
    g_by_size = g_cfg.reflections == 3 && (g_drawing.target_id == 7 || (g_drawing.target_id >= 8 && g_drawing.target_id <= 13));
    g_size_asked = false;
    {
        const CarDetailBySize by_size(g_by_size);
        const AsForOnePlayer whole;
        const u32 view = c.r[5].w[0];
        const bool as_first = LW(view) == 2 && eye_in(*of_car, view);
        const int seen_by = g_drawing.view_id;
        const bool of_race = seen_by >= 1 && seen_by <= kMirrorView && LW(var::CurrentGameFlowState) == 6 && view_place(seen_by).drawn;
        g_box_outside = of_race ? just_outside : nullptr;
        if (as_first) SW(view, 1);
        const LitLamps lamps(c, info);
        orig(c);
        g_box_outside = nullptr;                        // it may have gone before it asked
        if (as_first) SW(view, 2);
    }
    g_size_asked = true;
    g_by_size = was_by_size;
    if (DrawnCar *const d = car_drawn(info, g_at.slot); d && rigs < g_rigs.size()) d->sunlight = g_rigs[rigs].sunlight;           // the first light it asks for is the body's
    g_car_done.step = g_frame_no, g_car_done.view = g_drawing.view_id, g_car_done.way = way_back();
    g_car = was, g_at = was_at, g_plain_asked = was_plain;
}

void HOOK_Render__11WorldObjectP5eView(Ctx &c, void (*orig)(Ctx &))
{
    if (ferns_body(c.r[4].w[0])) return;
    const int seen_by = g_drawing.view_id;
    if (g_drawing.stage != Stage::world || seen_by < 1 || seen_by > kMirrorView || LW(var::CurrentGameFlowState) != 6 || !view_place(seen_by).drawn) return orig(c);
    g_world_object = c.r[4].w[0];
    g_box_outside = object_just_outside;
    orig(c);
    g_box_outside = nullptr;
}

// The game leaves out the wheels, brakes and plates which a car hides from the camera of its step, by a few coarse planes. Here pictures
// are drawn between two steps, each with a camera of its own: such parts came a step late as the camera turned (Photo Mode, 2026-12-23).
// All of them are given; the depth hides them. The last two answers choose another model and the PS2's shade: they stay the game's.
void HOOK_CullParts__13CarPartCullerPC8bVector3(Ctx &c, void (*orig)(Ctx &))
{
    constexpr u32 kHidden = 12, kPart = 32, kIsVisible = 24;                // four wheels, two blurs, four brakes, front and rear
    const u32 parts = c.r[4].w[0];
    orig(c);
    for (u32 i = 0; i < kHidden; ++i) SW(parts + i * kPart + kIsVisible, 1);
}

// A car is not drawn under four of the PS2's pixels: with the draw distance it stays as long as the things round it do.
void HOOK_GetPixelSize__5eViewPC8bVector3f(Ctx &c, void (*orig)(Ctx &))
{
    const u32 view = c.r[4].w[0];
    const bool its_own = !g_size_asked;                 // the first a car's Render asks for is of the car
    g_size_asked = true;
    orig(c);
    if (!its_own || g_cfg.draw_distance == 100 || !view || LW(view) < 1 || LW(view) > 3) return;
    c.r[2].d[0] = static_cast<u64>(static_cast<s64>(static_cast<s32>(c.r[2].w[0])) * g_cfg.draw_distance / 100);
}

void dashboard_with_its_wheel(Ctx &c, void (*orig)(Ctx &));             // recomp/runtime/pcsettings.cpp
void HOOK_RenderDashboard__13CarRenderInfoP5eViewP8bVector3P8bMatrix4(Ctx &c, void (*orig)(Ctx &))
{
    const u32 was = g_car, info = c.r[4].w[0], position = c.r[6].w[0], turned = c.r[7].w[0];
    if (!info || !position || !turned) return dashboard_with_its_wheel(c, orig);
    const app::CarPlaces::Place was_at = g_at;
    core::Affine now = read_matrix(turned);
    now.origin = read_vec3(position);
    g_car = info, g_dashboard = true;
    g_at = g_car_places.drawn(info + 1, now, g_frame_no);
    dashboard_with_its_wheel(c, orig);
    g_car = was, g_at = was_at, g_dashboard = false;
}

void HOOK_ReconnectAllModels__Fv(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
