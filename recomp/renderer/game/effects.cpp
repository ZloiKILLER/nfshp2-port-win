#include "game/effects.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <vector>

#include "app/glows.h"
#include "app/last_places.h"
#include "core/log.h"
#include "game/lamps_on.h"
#include "game/objects.h"
#include "game/old_file.h"
#include "game/pictures.h"
#include "game/views.h"
#include "game/wide.h"

namespace game {
namespace {

constexpr u32 kWorldTimeElapsed = kGp - 19560;          // seconds of the world's last step
constexpr float kHardUpTo = 0.15f, kSoftFrom = 0.6f;    // metres, half a particle's size: a spark is cut by the road, a cloud fades into it
constexpr float kShownAbove = 48.0f / 128;              // of a picture that is not blended: the part of it whose alpha is more is there, whole
constexpr u32 kShadowRamp = 0xbadb4475;                 // the picture's name: the edges of the shadow the PS2 lays round a car
constexpr u32 kStripTexture = kGp - 24404, kStripMatrix = kGp - 24400, kStripData = kGp - 24444;

struct Smoke {                                          // a cloud of one emitter's
    const Picture *picture;
    render::ParticleBatch batch;
};
struct Ribbon {
    const Picture *picture;
    render::WorldTriangles triangles;
};
std::vector<Smoke> g_smoke;
std::vector<Ribbon> g_ribbons;
app::StripPlaces g_strip_places;                        // of those that run along
std::array<std::optional<app::Glows>, kMirrorView + 1> g_glows;

struct Puff {                                           // a particle as it was a step before
    core::Vec3 position;
    core::Vec2 size;
    core::Vec4 colour;
    render::Rect cell;                                  // of its sheet
    float angle = 0;
    s16 life = 0;
    u32 frame = 0;
};
std::unordered_map<u32, Puff> g_puffs[kMirrorView + 1];     // by AcidParticle

// How a car moved in this step, for what is born on it.
core::Vec3 way_of(u32 car) { return car ? read_vec3(car + 112) * read_float(kWorldTimeElapsed) : core::Vec3{}; }

core::Vec4 curve(u32 basis, float t)                    // the emitter's key colours or sizes over a particle's life
{
    float m[16];
    read_floats(basis, m, 16);
    const float t2 = t * t, u[4] = {t2 * t, t2, t, 1};
    core::Vec4 out;
    float *to = &out.x;
    for (int i = 0; i < 4; ++i) to[i] = u[0] * m[i] + u[1] * m[4 + i] + u[2] * m[8 + i] + u[3] * m[12 + i];
    return out;
}

// The game's rules for what a car makes: nothing of it before the eyes of who sits in it.
bool in_sight(u32 car, u32 position, int view)
{
    enum : u32 { front_tires = 1, front_left = 5, front_right = 6, engine = 9, exhaust = 10, radiator = 11, front_plate = 26 };
    if (!car) return true;
    if (!(LW(car + 1300) >> view & 1)) return false;    // which views show the car
    const u32 camera = LW(view_at(view) + 56);
    const bool own = camera && LW(camera + 444) == car, mirror = view == kMirrorView;
    switch (position) {
    case exhaust: return !mirror && !own;
    case engine:
    case radiator:
    case front_plate: return mirror || !own;
    case front_tires:
    case front_left:
    case front_right: return !(own && LW(camera + 448));
    default: return true;
    }
}

float ahead_of(const world::Camera &eye, core::Vec3 p) { return core::dot(p - eye.position, eye.forward); }

void add_smoke(u32 group, int view)
{
    const u32 emitter = LW(group + 8), car = LW(group + 16), list = group + 20;
    const u32 info = emitter ? LW(emitter + 20) : 0;
    if (!info || !in_sight(car, LW(emitter + 88), view)) return;
    // the stones from under the wheels: dark blots on the dust behind the car, and only there
    if (view == kMirrorView && picture_fixes() && !strncmp(reinterpret_cast<const char *>(host(info + 8)), "XETT_GRAVEL", 11)) return;
    const world::Camera &eye = view_place(view).current;
    const u32 target = g_drawing.target;
    const float focal = read_float(view_at(view) + 8);  // the PS2's pixels a metre covers a metre away
    float most = read_float(emitter + 140), far_clip = read_float(emitter + 128);
    if (most == 0) most = 512;
    const float wide = 1 / std::max(read_float(target + 0x58), 0.01f), high = 0.875f / std::max(read_float(target + 0x5c), 0.01f);
    const float one_life = 1 / std::max(read_float(emitter + 56), 1e-3f);
    const int sheet_w = std::clamp<int>(static_cast<s8>(LB(emitter + 25)), 0, 8), sheet_h = std::clamp<int>(static_cast<s8>(LB(emitter + 26)), 0, 8);
    const core::Vec2 cell{1.0f / static_cast<float>(1 << sheet_w), 1.0f / static_cast<float>(1 << sheet_h)};
    const core::Vec3 way = way_of(car);

    Smoke cloud;
    cloud.picture = picture_of(info);
    cloud.batch.blend = LB(info + 118) == 0x48 ? render::Blend::add : render::Blend::lerp;
    cloud.batch.order = picture_words(info).order;      // the showroom's haze lies over its floor, smoke among the trees by distance
    if (LB(info + 118) == 0x0a) cloud.batch.alpha_cut = kShownAbove;
    else cloud.batch.soft_depth = 0.4f;
    cloud.batch.views = view_bit(view);
    int count = 0;
    for (u32 part = LW(list); part && part != list && count < 4096; part = LW(part), ++count) {
        const core::Vec3 at = read_vec3(part + 16);
        const float away = ahead_of(eye, at);
        // The game drops a puff past its emitter's far distance and under one pixel at once; here it fades out past them.
        const float far_out = far_clip * 1.25f;
        if (away <= 0.05f || away >= far_out) continue;
        const s16 life = static_cast<s16>(LH(part + 8));
        const float t = 1 - static_cast<float>(life) * 0.0009765625f * one_life;
        const core::Vec4 extra = curve(emitter + 320, t);
        const float pixels = std::min(std::max(extra.x, 0.0f) * focal / away, most);
        if (pixels <= 0.5f) continue;
        const float fade = (away > far_clip ? (far_out - away) / (far_out - far_clip) : 1) * (pixels < 1 ? (pixels - 0.5f) * 2 : 1);
        const float metres = pixels * away / focal;
        Puff now;
        now.position = at;
        now.size = {metres * wide, metres * high};
        const core::Vec4 c = curve(emitter + 256, t);
        auto part_of = [](float v) { return std::clamp(v, 0.0f, 255.0f) / 128; };
        now.colour = {part_of(c.x), part_of(c.y), part_of(c.z), part_of(c.w) * fade};
        u32 angle = LH(part + 10);
        const int delta = static_cast<int>(extra.y);
        angle = (angle & 1 ? angle - static_cast<u32>(delta) : angle + static_cast<u32>(delta)) & 0xffff;
        now.angle = static_cast<float>(angle) * (2 * core::kPi / 65536);
        now.life = life, now.frame = g_frame_no;
        const int frame = LB(part + 31);
        now.cell.low = {static_cast<float>(frame & ((1 << sheet_w) - 1)) * cell.x, static_cast<float>(frame >> sheet_w & ((1 << sheet_h) - 1)) * cell.y};
        now.cell.high = now.cell.low + cell;

        Puff &kept = g_puffs[view][part];
        const bool known = kept.frame + 1 == g_frame_no && kept.life >= life && core::length(kept.position - at) < 8;
        const Puff before = known ? kept : [&] { Puff b = now; b.position = at - way; return b; }();
        kept = now;
        render::Particle p;
        p.previous_position = before.position, p.position = now.position;
        p.previous_size = before.size, p.size = now.size;
        p.previous_colour = before.colour, p.colour = now.colour;
        p.angle = now.angle;
        const float turned = now.angle - before.angle;
        p.previous_angle = now.angle - (turned - 2 * core::kPi * std::floor(turned / (2 * core::kPi) + 0.5f));
        p.previous_uv = before.cell, p.uv = now.cell;
        p.soft = std::clamp((std::max(now.size.x, now.size.y) / 2 - kHardUpTo) / (kSoftFrom - kHardUpTo), 0.0f, 1.0f);
        cloud.batch.particles.push_back(p);
    }
    if (!cloud.batch.particles.empty()) g_smoke.push_back(std::move(cloud));
}

// ---- polygons ----

core::Vec4 colour_of(u32 rgba, u32 alpha_bits)
{
    auto part = [rgba](int by) { return static_cast<float>(rgba >> by & 0xff) / 128; };
    core::Vec4 c{part(0), part(8), part(16), part(24)};
    if (alpha_bits == 0x0a) c.w = 1;                    // it covers whatever its alpha says
    if (alpha_bits == 0x42) c.x = c.y = c.z = 0;        // it takes light away
    return c;
}

render::WorldTriangles &ribbon_for(u32 info)
{
    const Picture *picture = picture_of(info);
    const render::Blend blend = LB(info + 118) == 0x48 ? render::Blend::add : render::Blend::lerp;
    const PictureWords words = picture_words(info);
    const bool solid = LB(info + 118) == 0x0a, on_ground = !words.sorted && !solid;
    const std::uint8_t views = view_bit(g_drawing.view_id);
    if (!g_ribbons.empty()) {
        Ribbon &last = g_ribbons.back();
        if (last.picture == picture && last.triangles.blend == blend && last.triangles.order == words.order && last.triangles.views == views &&
            last.triangles.solid == solid && (on_ground || solid)) return last.triangles;
    }
    Ribbon &r = g_ribbons.emplace_back();
    r.picture = picture;
    r.triangles.blend = blend, r.triangles.order = words.order, r.triangles.views = views;
    r.triangles.solid = solid;
    r.triangles.depth_bias = on_ground ? 0.03f : 0, r.triangles.layer = std::clamp(words.layer, 0, 3);
    return r.triangles;
}

// A showroom's car is drawn before the wall behind it and once more after: the wall covers the first one's shade and glows.
bool under_the_wall() { return g_drawing.stage == Stage::menu_cars; }

bool strips_wanted() { return g_drawing.view_id >= 1 && g_drawing.view_id <= kMirrorView && !under_the_wall(); }

// A strip of corners in a space of its own, `matrix`: a bMatrix4 or 0.
void add_strip(u32 info, u32 matrix, const Corner *corners, int count)
{
    if (count < 3 || !strips_wanted()) return;
    render::WorldTriangles &to = ribbon_for(info);
    const core::Affine place = matrix ? read_matrix(matrix) : core::Affine{};
    const core::Affine back = objects_car_way();        // on a car: from its place now to the one a step before
    const auto first = static_cast<std::uint32_t>(to.vertices.size());
    std::vector<core::Vec3> now;
    for (int i = 0; i < count; ++i) now.push_back(place.point(corners[i].at));
    std::vector<core::Vec3> before;
    if (g_drawing.runs_along) before = g_strip_places.before(static_cast<std::uint64_t>(info) << 8 | static_cast<std::uint64_t>(g_drawing.view_id), now);
    for (int i = 0; i < count; ++i) {
        render::WorldVertex v;
        const auto n = static_cast<std::size_t>(i);
        v.position = now[n];
        v.previous_position = before.empty() ? back.point(now[n]) : before[n];
        v.colour = colour_of(corners[i].colour, LB(info + 118));
        v.uv = corners[i].uv;
        to.vertices.push_back(v);
    }
    for (int i = 2; i < count; ++i) {
        const auto n = first + static_cast<std::uint32_t>(i);
        if (i & 1) to.indices.insert(to.indices.end(), {n - 1, n - 2, n});
        else to.indices.insert(to.indices.end(), {n - 2, n - 1, n});
    }
}

} // namespace

void effects_pieces(u32 picture_info, std::span<const Corner> corners)
{
    if (corners.empty() || !strips_wanted()) return;
    render::WorldTriangles &to = ribbon_for(picture_info);
    const u32 alpha_bits = LB(picture_info + 118);
    const auto first = static_cast<std::uint32_t>(to.vertices.size());
    for (const Corner &c : corners) to.vertices.push_back({c.at, c.at, colour_of(c.colour, alpha_bits), c.uv});
    for (std::uint32_t n = first; n + 3 < to.vertices.size(); n += 4) to.indices.insert(to.indices.end(), {n, n + 1, n + 2, n + 2, n + 1, n + 3});
}

void effects_begin()
{
    g_smoke.clear(), g_ribbons.clear();
    g_strip_places.begin_step();
    for (auto &g : g_glows) g.reset();
    if (g_frame_no % 300 == 0)
        for (auto &puffs : g_puffs) std::erase_if(puffs, [](const auto &p) { return p.second.frame + 1 < g_frame_no; });
}

void effects_end(render::Frame &frame)
{
    struct Sums {
        int frames = 0;
        std::size_t clouds = 0, puffs = 0, strips = 0, glows = 0, without_picture = 0;
    };
    static Sums sums;
    for (Smoke &s : g_smoke) {
        s.batch.texture = ref_of(s.picture);
        if (!s.batch.texture.valid()) {                 // on its way to the card yet
            ++sums.without_picture;
            continue;
        }
        ++sums.clouds, sums.puffs += s.batch.particles.size();
        frame.particles.push_back(std::move(s.batch));
    }
    for (Ribbon &r : g_ribbons) {
        r.triangles.texture = ref_of(r.picture);
        if (!r.triangles.texture.valid()) {
            ++sums.without_picture;
            continue;
        }
        ++sums.strips;
        frame.world_triangles.push_back(std::move(r.triangles));
    }
    for (int view = 1; view <= kMirrorView; ++view) {
        if (!g_glows[static_cast<size_t>(view)]) continue;
        const std::size_t first = frame.particles.size();
        g_glows[static_cast<size_t>(view)]->give(frame.particles);
        for (std::size_t i = first; i < frame.particles.size(); ++i) frame.particles[i].views = view_bit(view), sums.glows += frame.particles[i].particles.size();
    }
    if (++sums.frames >= 600) {
        const std::size_t n = static_cast<std::size_t>(sums.frames);
        core::log_info("a step's effects: {} clouds of {} puffs, {} strips, {} glows; {} left out for want of a picture in {} steps", sums.clouds / n, sums.puffs / n, sums.strips / n,
                       sums.glows / n, sums.without_picture, n);
        sums = {};
    }
}

} // namespace game

using namespace game;

void HOOK_RenderEffects__16AcidEffectSystemP5eView(Ctx &c, void (*)(Ctx &))
{
    const u32 system = c.r[4].w[0], view = c.r[5].w[0];
    const int id = view ? static_cast<int>(LW(view)) : 0;
    if (!system || id < 1 || id > kMirrorView || !view_place(id).drawn) return;
    int groups = 0;
    for (u32 group = LW(system); group && group != system && groups < 2048; group = LW(group), ++groups) add_smoke(group, id);
}

void HOOK_eAttachDirectData__FP11TextureInfofPvUs(Ctx &, void (*)(Ctx &)) {}

void HOOK_eRenderLightFlare__FP5eViewP11eLightFlareP8bMatrix4f(Ctx &c, void (*)(Ctx &))
{
    const u32 view = c.r[4].w[0], flare = c.r[5].w[0], at = c.r[6].w[0];
    const float strength = flare ? lamp_glow(LW(flare + 8), c.f[12].f) : 0;
    c.r[2].d[0] = 0;
    const int id = view ? static_cast<int>(LW(view)) : 0;
    if (strength <= 0 || !at || id < 1 || id > kMirrorView || !LB(flare + 12) || !view_place(id).drawn || under_the_wall()) return;
    auto &glows = g_glows[static_cast<size_t>(id)];
    if (!glows) {
        app::Glows::Pictures pictures;
        for (u32 i = 0; i < world::kGlowPictureCount; ++i)
            if (const u32 info = LW(var::eLightFlareTextureInfos + i * 4)) pictures[i] = ref_of(picture_of(info));
        // RenderSingleFlare's sizes go by eView::H, the same in every view: the mirror and half a screen have the glows of a whole one
        glows.emplace(pictures, app::GlowEyes{view_place(id).previous, view_place(id).current, 192 / std::max(read_float(view + 8), 1.0f)});
    }
    const core::Affine place = read_matrix(at), back = objects_car_way();
    const core::Vec3 position = place.point(read_vec3(flare + 48)), direction = place.direction(read_vec3(flare + 64));
    glows->add(static_cast<s8>(LB(flare + 13)), static_cast<s16>(LH(flare + 14)), back.point(position), position, back.direction(direction), direction, strength);
    c.r[2].d[0] = 1;
}

void HOOK_Render3D__5ePolyP11TextureInfoP8bMatrix4i(Ctx &c, void (*)(Ctx &))
{
    const u32 poly = c.r[4].w[0], info = c.r[5].w[0], matrix = c.r[6].w[0];
    if (!poly || !info) return;
    static constexpr u32 kOrder[4] = {0, 1, 3, 2};
    Corner corners[4];
    for (u32 i = 0; i < 4; ++i) {
        const u32 n = kOrder[i], uv = poly + 0x50 + n * 12;
        corners[i] = {read_vec3(poly + 0x10 + n * 16), LW(poly + 0x80 + n * 4), {read_float(uv), read_float(uv + 4)}};
    }
    add_strip(info, matrix, corners, 4);
}

// The strips are written into the frame's memory by the game's own functions; what they wrote is read when a strip is done.
void HOOK_eBeginStrip__FP11TextureInfoiP8bMatrix4(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
void HOOK_eAddVertex__Ffff(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
void HOOK_eAddVertex__FRC8bVector3(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
void HOOK_exBeginStrip__FP11TextureInfoiP8bMatrix4(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
void HOOK_exEndStrip__Fv(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
void HOOK_eEndStrip__Fv(Ctx &c, void (*)(Ctx &))
{
    c.r[2].d[0] = 1;
    const u32 data = LW(kStripData), info = LW(kStripTexture), matrix = LW(kStripMatrix);
    if (!data || !info) return;
    const int count = static_cast<int>(LW(data + 4) & 0xff);
    const u32 room = static_cast<u32>(count + 3) & ~3u, places = data + 5 * 4, colours = places + room * 12 + 4, uvs = colours + room * 4 + 4;
    std::vector<Corner> corners(static_cast<size_t>(count));
    for (u32 i = 0; i < corners.size(); ++i) {
        const u32 at = places + (i / 4) * 48 + (i % 4) * 4, uv = uvs + i * 8;
        const float a = read_float(uv), b = read_float(uv + 4);
        corners[i] = {{read_float(at), read_float(at + 16), read_float(at + 32)}, LW(colours + i * 4), i & 1 ? core::Vec2{b, a} : core::Vec2{a, b}};   // every other one is written the other way round
    }
    // Round and under a car. In the menus the floor is a picture with no depth to lay a shade on: there the car keeps the game's own.
    if (objects_car_now() && LW(var::CurrentGameFlowState) != 3) {
        if (LW(info + 32) == kShadowRamp) {
            if (g_cfg.shadows != 0) return;             // it has a shadow of its own shape
        } else {
            std::vector<core::Vec3> places_of;
            for (const Corner &p : corners) places_of.push_back(p.at);
            if (count > 0) objects_car_patch(info, static_cast<float>(corners[0].colour >> 24) / 128, places_of);
            return;
        }
    }
    add_strip(info, matrix, corners.data(), count);
}
