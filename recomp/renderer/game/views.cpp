#include "game/views.h"

#include <algorithm>
#include <cmath>

#include "app/camera_focus.h"
#include "app/last_places.h"
#include "game/engine.h"
#include "game/old_file.h"
#include "game/objects.h"
#include "game/pictures.h"
#include "game/track.h"
#include "game/wide.h"
#include "import/world/fog_curve.h"
#include "render/visibility.h"

int pc_photo_filter();
int pc_drive_view(u32 camera);          // which of its places on the car a player's camera was put at

namespace game {
namespace {

constexpr float kFarthest = 10000;                      // metres: the game's own cameras see as far
constexpr u32 kForceBlackAndWhite = kGp - 24048;
constexpr float kScreenWidth = 512, kScreenHeight = 444;           // of the 448 lines a television showed 444

// The menus' depth has fewer steps than a race's, so what lies on something stands further before it there, and all that is see-through
// does (EcstasyE.cpp, ZRanges and AttachAlphaPolys).
constexpr render::LayerStep kMenuLayers{0.0038603f, 4.5957e-5f, 1};

struct Known {
    ViewPlace now;
    u32 frame = 0;
    app::Eye eye;                       // whose picture it was last
    float grey = 0;                     // as it was given last
};
Known g_views[kViewCount];
std::vector<u32> g_new_movers;          // the CameraMovers made since the last step was drawn

core::Vec3 column(u32 matrix, u32 n) { return {read_float(matrix + n * 4), read_float(matrix + 16 + n * 4), read_float(matrix + 32 + n * 4)}; }

// Lines of the target that are on the screen.
float lines_of(u32 target)
{
    const float y = static_cast<float>(static_cast<s32>(LW(target + 0x18))), h = static_cast<float>(static_cast<s32>(LW(target + 0x20)));
    return std::min(y + h, kScreenHeight) - y;
}

// How much of the players' whole picture a target has, by its lines.
float share_of(u32 target)
{
    float top = kScreenHeight, bottom = 0;
    for (const int id : {1, 2})
        if (const u32 t = target_of(view_at(id))) {
            const float y = static_cast<float>(static_cast<s32>(LW(t + 0x18)));
            top = std::min(top, y), bottom = std::max(bottom, y + lines_of(t));
        }
    return bottom > top ? std::clamp(lines_of(target) / (bottom - top), 0.1f, 1.0f) : 1.0f;
}

// How wide the game's view is over its height: its picture's pixels are not square, and by its own measure of them they are not quite as
// wide as the screen makes them.
float aspect_of(u32 target)
{
    const float wide = static_cast<float>(static_cast<s32>(LW(target + 0x1c))) / std::max(read_float(target + 0x58), 0.01f);
    const float high = lines_of(target) / std::max(read_float(target + 0x5c), 0.01f);
    return wide / std::max(high, 1.0f) / (wide_now() ? native_narrow() : 1.0f);
}

world::Camera camera_of(u32 view, u32 target, float height)
{
    const u32 matrix = LW(view + 68), camera = LW(view + 56);
    world::Camera c;
    c.forward = core::normalize(column(matrix, 2));
    c.up = core::normalize(column(matrix, 1)) * -1.0f;
    // where the eye is, by the matrix: a view may be turned after its camera was read
    const core::Vec3 right = column(matrix, 0), down = column(matrix, 1), ahead = column(matrix, 2), moved = read_vec3(matrix + 48);
    c.position = right * -moved.x + down * -moved.y + ahead * -moved.z;
    const float focal = read_float(target + 0x5c) * read_float(view + 8);
    if (focal > 0 && height > 0) c.fov_y = 2 * std::atan(height * 0.5f / focal);
    c.near_distance = std::clamp(read_float(view + 12), 0.05f, 10.0f);
    c.far_distance = kFarthest;
    if (camera && LW(var::DrawDepthOfField)) {
        const float forced_distance = read_float(var::FocalDistance), forced_depth = read_float(var::DepthOfField);
        app::set_focus(c, forced_distance != 0 ? forced_distance : read_float(camera + 116), forced_depth != 0 ? forced_depth : read_float(camera + 120),
                       static_cast<int>(LW(var::dofNumTransitionSlots)));
    }
    return c;
}

render::Rect place_of(u32 target)
{
    const float x = static_cast<float>(static_cast<s32>(LW(target + 0x14))) / kScreenWidth, y = static_cast<float>(static_cast<s32>(LW(target + 0x18))) / kScreenHeight;
    const float w = static_cast<float>(static_cast<s32>(LW(target + 0x1c))) / kScreenWidth, h = static_cast<float>(static_cast<s32>(LW(target + 0x20))) / kScreenHeight;
    const WindowSize window = engine_window();
    const app::PictureBox box = picture_now();
    const auto at = [&](float across, float down) {
        return core::Vec2{(static_cast<float>(box.left) + std::min(across, 1.0f) * static_cast<float>(box.width)) / static_cast<float>(std::max(window.width, 1)),
                          (static_cast<float>(box.top) + std::min(down, 1.0f) * static_cast<float>(box.height)) / static_cast<float>(std::max(window.height, 1))};
    };
    return {at(x, y), at(x + w, y + h)};
}

world::Fog fog_of(u32 view, float near_distance)
{
    if (!LW(var::DrawFog)) return {};
    const u32 weather = call(fn::GetWeatherQuery, {view});
    if (!weather) return {};
    const float amount = std::clamp(read_float(weather + 4), 0.0f, 1.0f), first = read_float(weather + 20);
    if (amount <= 0) return {};
    static struct { float first = 1e9f; disc::FogCurve curve; } made[8];
    static unsigned next;
    const float at = std::round(first * 8) / 8;
    const auto known = std::find_if(std::begin(made), std::end(made), [at](const auto &m) { return m.first == at; });
    auto &m = known != std::end(made) ? *known : made[next++ % 8];
    if (m.first != at) m.first = at, m.curve = disc::fog_curve(at);
    const u32 colour = LW(weather + 16);
    // The table goes by the depth buffer's steps: with a nearer near plane the same steps lie nearer.
    const float nearer = near_distance / 0.5f;
    auto part = [colour](int by) { return static_cast<float>(colour >> by & 0xff) / 255; };
    return {{part(0), part(8), part(16)}, amount, m.curve.start * nearer, m.curve.full * nearer, m.curve.power};
}

// A boost leaves the picture before in this one: DisplayRadialBlur, DisplayBlendPrevious.
render::Trail trail_of(u32 view, int player)
{
    const u32 mask = LW(view + 108);
    if (!mask) return {};
    const u32 at = static_cast<u32>(player);
    return {ref_of(picture_of(mask)), static_cast<float>(LB(var::nRadialAlphaEdge + at)) / 128, static_cast<float>(LB(var::nRadialAlphaCenter + at)) / 128};
}

} // namespace

const ViewPlace &view_place(int id) { return g_views[id].now; }

app::PictureBox picture_now()
{
    const WindowSize window = engine_window();
    return app::picture_box(window.width, window.height, 4.0f / 3 / (wide_now() ? native_narrow() : 1.0f));
}

u32 mirror_texture()
{
    static u32 texture, known_in = ~0u;
    if (known_in != g_frame_no) {
        known_in = g_frame_no;
        const u32 target = target_of(view_at(kMirrorView));
        texture = target ? call(fn::GetTextureInfo, {target}) : 0;
    }
    return texture;
}

void views_begin()
{
    const WindowSize window = engine_window();
    for (int id = 1; id <= kMirrorView; ++id) {
        Known &k = g_views[id];
        const u32 view = view_at(id), target = target_of(view);
        const bool was = k.now.drawn && k.frame + 1 == g_frame_no;
        k.now.drawn = target != 0 && LW(view + 68) != 0;
        if (!k.now.drawn) continue;
        k.frame = g_frame_no;
        const float lines = id == kMirrorView ? static_cast<float>(static_cast<s32>(LW(target + 0x20))) : lines_of(target);
        k.now.current = camera_of(view, target, lines);
        if (id != kMirrorView) k.now.current.share = share_of(target);
        k.now.lines = lines / std::max(read_float(target + 0x5c), 0.01f);               // as many as if its pixels were square
        app::Eye eye{LW(view + 56), pc_drive_view(LW(view + 56)), k.now.current};
        if (const u32 mover = LW(view + 60); mover != view + 60) {      // the list's first moves the camera
            constexpr u32 kZoneFreeze = 13, kZonePreview = 14, kCubicDamper = 17;
            const u32 type = LW(mover + 8);
            eye.mover = mover;
            eye.new_mover = std::ranges::find(g_new_movers, mover) != g_new_movers.end();
            eye.takes_over = type == kZoneFreeze || type == kZonePreview || type == kCubicDamper;
        }
        k.now.cut = !was || !app::goes_on(k.eye, eye);
        k.now.previous = k.now.cut ? eye.at : k.eye.at;
        k.eye = eye;
        k.now.place = place_of(target);
        if (LW(view + 108)) (void)picture_of(LW(view + 108));           // the trail's mask: on the card by the frame's end
        const core::Vec2 size = k.now.place.high - k.now.place.low;
        if (id == kMirrorView) {                            // its picture is made as wide
            k.now.aspect = static_cast<float>(static_cast<s32>(LW(target + 0x1c))) * read_float(target + 0x5c) /
                           std::max(static_cast<float>(static_cast<s32>(LW(target + 0x20))) * read_float(target + 0x58), 1.0f);
        } else {
            const float shown = size.x * static_cast<float>(window.width) / std::max(size.y * static_cast<float>(window.height), 1.0f);
            k.now.aspect = aspect_of(target);
            k.now.stretch = shown / k.now.aspect;
        }
    }
    g_new_movers.clear();
}

void views_end(render::Frame &frame, std::vector<render::VisibleInstance> (&shown)[kViewCount])
{
    const Track *track = track_now();
    const bool in_menu = LW(var::CurrentGameFlowState) == 3;
    // the mirror has a picture of its own and comes first
    for (const int id : {kMirrorView, 1, 2}) {
        const ViewPlace &p = g_views[id].now;
        if (!p.drawn) continue;
        const u32 view = view_at(id);
        render::View v;
        v.kind = id == kMirrorView ? render::ViewKind::mirror : id == 2 ? render::ViewKind::player_two : render::ViewKind::main;
        v.player = id == 2 ? 1 : 0;
        v.previous = p.previous, v.current = p.current, v.cut = p.cut;
        v.place = p.place;
        if (id == kMirrorView) {
            v.picture_height = std::max(64, picture_now().height * 64 / 448);              // it is shown 192 x 64 of the screen's 512 x 448
            v.picture_width = static_cast<int>(static_cast<float>(v.picture_height) * p.aspect + 0.5f);
        }
        v.stretch = p.stretch;
        v.lines = p.lines;
        if (in_menu) v.layer = kMenuLayers;
        v.instances = std::move(shown[id]);
        v.draws_sky = !in_menu;
        if (id != kMirrorView) {                            // eAttachFog: the mirror has none
            v.fog = fog_of(view, p.current.near_distance);
            v.shift = view_shift(id);
            v.trail = trail_of(view, id - 1);
            // a ticket or an arrest: in the half of the player who got it
            v.grey = (!g_cfg.color_busted && LW(view + 116)) || LW(kForceBlackAndWhite) ? 1.0f : 0.0f;
            v.previous_grey = p.cut ? v.grey : g_views[id].grey;
            g_views[id].grey = v.grey;
        }
        if (const u32 light = LW(view + 112)) v.light = light_rig_of(light);
        if (track && !in_menu) track_seen(*track, v, p.aspect, 1);
        frame.views.push_back(std::move(v));
    }
}

void new_mover(u32 mover) { g_new_movers.push_back(mover); }

} // namespace game

// CameraMover's own constructor, which all of them go through.
void HOOK___11CameraMoveri16CameraMoverTypes(Ctx &c, void (*orig)(Ctx &))
{
    game::new_mover(c.r[4].w[0]);
    orig(c);
}
