#include "game/track.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>

#include "app/last_places.h"
#include "core/files.h"
#include "core/jobs.h"
#include "core/log.h"
#include "game/engine.h"
#include "game/ferns.h"
#include "game/objects.h"
#include "game/old_file.h"
#include "game/pictures.h"
#include "game/views.h"
#include "import/loading.h"
#include "import/tracks.h"
#include "native.h"
#include "render/visibility.h"

std::string host_exe_dir();

namespace game {
namespace {

enum Flow : u32 { kInMenus = 3, kLoadingTrack = 5, kRacing = 6 };
constexpr u32 kSectionCount = 300;
constexpr int kSceneryHidden = 0x10;                    // SceneryInstance::ExcludeFlags
constexpr float kReflectionHeight = 0.95f;              // of the point a car's surroundings are seen from, metres
constexpr float kReflectionReach = 32;                  // metres: how far the game's pictures of them look (the sky apart). Reflections: High looks as far as the eye
constexpr std::uint64_t kReflectedSky = 2;

struct Wish {
    int number = 0;
    bool backward = false;
    friend bool operator==(Wish, Wish) = default;
};

struct Shown : Track {
    Wish wish;
    bool refused = false;               // the card had no memory for it
    // where the game keeps the flags of each instance, and by what that was worked out
    std::vector<u32> flags_at;
    std::vector<u32> headers;
};

std::unique_ptr<Shown> g_track;
std::future<std::unique_ptr<Shown>> g_reading;
Wish g_asked;
u32 g_retry;                            // after a refusal: the frame it is read again in; 0: there was none
bool g_shown;

std::unique_ptr<Shown> read_track(Wish wish)
{
    const auto began = std::chrono::steady_clock::now();
    static const char *elsewhere = getenv("HP2_DATA");          // as disc.cpp
    static const core::FileTree data((elsewhere ? std::filesystem::path(elsewhere) : std::filesystem::path(host_exe_dir())) / "data");
    static core::JobPool jobs(std::max(2u, std::thread::hardware_concurrency() / 2));
    auto track = std::make_unique<Shown>();
    track->wish = wish;
    static const char *replacements = getenv("HP2_REPLACE");
    disc::Loading loading(data, jobs, replacements ? replacements : "");
    auto scene = disc::load_track(loading, wish.number, wish.backward ? world::Direction::backward : world::Direction::forward);
    for (const std::string &trouble : loading.troubles()) core::log_warning("{}", trouble);
    if (!scene) {
        core::log_error("track {}: {}", wish.number, scene.error());
        return track;
    }
    track->scene = std::move(*scene);
    world::TrackScene &s = track->scene;
    const auto library = engine().add_library(s.assets);
    if (!library) {
        core::log_error("track {}: {}", wish.number, library.error());
        track->refused = true;
        return track;
    }
    track->library = *library;
    for (world::Instance &i : s.instances) i.library = *library;
    if (s.sky) s.sky->library = *library;
    if (s.reflection_sky) s.reflection_sky->library = *library;
    const auto scenery = engine().add_scenery(*library, s.instances, s.ranks);
    if (scenery) track->scenery = *scenery;
    else {
        core::log_error("track {}: {}", wish.number, scenery.error());
        track->refused = true;
    }
    track->only_for_zones = s.only_for_zones;
    track->ground = app::SeenGround(s);
    for (world::Texture &t : s.assets.textures) t.rgba = {};
    for (world::Mesh &m : s.assets.meshes) m.vertices = {}, m.indices = {}, m.bones = {};
    s.ground = {};
    track->hidden.assign(s.instances.size(), 0);
    core::log_info("track {} {}{}: {} things, {:.2f} s", wish.number, s.name, wish.backward ? ", backwards" : "", s.instances.size(),
                   std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
    return track;
}

struct Leaving {
    render::SceneryId scenery;
    world::LibraryId library;
    u32 frame;
};
std::vector<Leaving> g_leaving;

void take()
{
    std::unique_ptr<Shown> fresh = g_reading.get();
    if (g_track) g_leaving.push_back({g_track->scenery, g_track->library, g_frame_no});
    g_track = std::move(fresh);
    g_retry = 0;
    if (!g_track->refused) return;
    pictures_spare();
    g_retry = g_frame_no + 120;
}

std::uint64_t place_key(core::Vec3 p)
{
    const std::uint64_t x = std::bit_cast<std::uint32_t>(p.x), y = std::bit_cast<std::uint32_t>(p.y), z = std::bit_cast<std::uint32_t>(p.z);
    return (x << 32 | y) * 0x9e3779b97f4a7c15u ^ z * 0xff51afd7ed558ccdu;
}

// The game's record of every thing of the scenery, by its section and its place.
void find_flags(Shown &t)
{
    t.flags_at.assign(t.scene.instances.size(), 0);
    std::size_t found = 0;
    for (const world::Section &section : t.scene.sections) {
        const u32 number = static_cast<u32>(section.number), header = number < kSectionCount ? t.headers[number] : 0;
        if (!header) continue;
        std::unordered_multimap<std::uint64_t, u32> places;
        const u32 first = LW(header + 28), count = LW(header + 32);
        for (u32 i = 0; i < count && i < 20000; ++i) places.emplace(place_key(read_vec3(first + i * 48 + 16)), first + i * 48);
        for (std::uint32_t i = section.first_instance; i < section.first_instance + section.instance_count; ++i) {
            const auto at = places.find(place_key(t.scene.instances[i].current.origin));
            if (at == places.end()) continue;
            t.flags_at[i] = at->second + 14;
            places.erase(at);                           // two things at one place: one record each
            ++found;
        }
    }
    core::log_info("track {}: {} of {} things known to the game", t.wish.number, found, t.scene.instances.size());
}

void read_hidden(Shown &t)
{
    bool same = t.headers.size() == kSectionCount;
    if (!same) t.headers.assign(kSectionCount, 0);
    for (u32 n = 0; n < kSectionCount; ++n)
        if (const u32 header = LW(var::ScenerySectionHeaderTable + n * 4); header != t.headers[n]) t.headers[n] = header, same = false;
    if (!same) find_flags(t);
    for (std::size_t i = 0; i < t.flags_at.size(); ++i) t.hidden[i] = t.flags_at[i] && (LH(t.flags_at[i]) & kSceneryHidden);
    ferns_hidden(t.scene, t.flags_at, !same, t.hidden);
}

world::Camera face_camera(const core::Affine &body, render::ReflectionFace face)
{
    using render::ReflectionFace;
    world::Camera c;
    c.position = body.point({0, 0, kReflectionHeight});
    c.fov_y = core::kPi / 2;
    c.far_distance = 10000;
    c.up = body.z;
    switch (face) {
    case ReflectionFace::forward: c.forward = body.x; break;
    case ReflectionFace::right: c.forward = -body.y; break;
    case ReflectionFace::back: c.forward = -body.x; break;
    case ReflectionFace::left: c.forward = body.y; break;
    case ReflectionFace::up: c.forward = body.z, c.up = -body.x; break;                 // the pictures' edges meet as a cube's do
    case ReflectionFace::down: c.forward = -body.z, c.up = body.x; break;
    }
    return c;
}

// The car whose surroundings all paint and glass in a player's view reflect: the one the view's camera follows, or the player's own. That is
// how the game chooses for the first player (UpdateEnvironmentMapCameras); it had one set of pictures, also for two.
u32 reflecting_car(int id)
{
    constexpr u32 kMovers = 60, kMethods = 40, kGetCarToFollow = 112;       // eView's list; a method: what to add to `this`, a number, the function
    if (!LW(var::pCurrentWorld)) return 0;
    const u32 movers = view_at(id) + kMovers, mover = LW(movers);
    if (mover && mover != movers) {
        const u32 method = LW(mover + kMethods) + kGetCarToFollow;
        if (const u32 car = call(LW(method + 4), {mover + static_cast<u32>(static_cast<s32>(static_cast<s16>(LH(method))))})) return car;
    }
    const u32 player = LW(var::pPlayersByIndex + static_cast<u32>(id - 1) * 4);
    return player ? LW(player + 4) : 0;
}

core::Affine upright(core::Affine a)                    // without what the game put into its scale
{
    a.x = core::normalize(a.x), a.y = core::normalize(a.y), a.z = core::normalize(a.z);
    return a;
}

} // namespace

void track_begin()
{
    const u32 flow = LW(var::CurrentGameFlowState);
    const Wish wish{static_cast<int>(LW(var::TheRaceParameters)), LW(var::TheRaceParameters + 12) != 0};
    if ((flow == kLoadingTrack || flow == kRacing) && wish.number > 0) {
        if (g_reading.valid() && !(g_asked == wish)) take();                            // another one after all
        const bool again = g_retry && g_frame_no >= g_retry;
        if (!g_reading.valid() && (!(g_track && g_track->wish == wish) || again)) {
            g_asked = wish;
            (void)engine();                             // on this thread first: the card is ready before the reading begins
            g_reading = std::async(std::launch::async, read_track, wish);
        }
    }
    const bool waits = flow == kRacing && !g_retry;     // a race does not stand still for the second try
    if (g_reading.valid() && (waits || g_reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) take();
    std::erase_if(g_leaving, [](const Leaving &l) {
        if (g_frame_no - l.frame < 4) return false;
        if (l.scenery.valid()) engine().remove_scenery(l.scenery);
        if (l.library.valid()) engine().remove_library(l.library);
        return true;
    });
    g_shown = flow == kRacing && g_track && g_track->wish == wish && g_track->scenery.valid();
    if (g_shown) read_hidden(*g_track);
}

const Track *track_now() { return g_shown ? g_track.get() : nullptr; }

void track_seen(const Track &track, render::View &view, float aspect, float lod_scale)
{
    render::VisibilityRules what;
    what.aspect = aspect;
    what.lod_scale = lod_scale * static_cast<float>(g_cfg.draw_distance) / 100;
    what.farthest = view.farthest;
    what.hidden = track.hidden;
    const bool face = view.kind == render::ViewKind::reflection_face;
    if (face) what.leave_out = world::InstanceFlag::not_in_reflection;
    if (view.kind == render::ViewKind::mirror) what.leave_out = world::InstanceFlag::not_in_mirror;
    // A zone lists what the console could see from it, as far as it drew and as wide as its picture was.
    what.whole_track = !face && (g_cfg.draw_distance != 100 || native_narrow() < 0.74f);
    what.only_for_zones = track.only_for_zones;
    render::find_visible_scenery(track.scene, view.previous, view.current, what, view.scenery);
    if (g_cfg.max_detail && !face && (view.kind != render::ViewKind::mirror || g_cfg.reflections != 3))
        for (render::VisibleInstance &i : view.scenery) i.lod = 0;
}

void track_faces(render::Frame &frame)
{
    const Track *track = track_now();
    if (!track || objects_cars().empty()) return;
    std::uint32_t sky = world::kNone;
    if (const auto &own = track->scene.reflection_sky ? track->scene.reflection_sky : track->scene.sky) {
        world::Instance s = *own;
        s.id = s.owner = kReflectedSky;
        sky = static_cast<std::uint32_t>(frame.instances.size());
        frame.instances.push_back(s);
    }
    using render::ReflectionFace;
    std::vector<render::View> faces;
    for (const int id : {1, 2}) {
        const u32 car = view_place(id).drawn ? reflecting_car(id) : 0;
        if (!car) continue;
        core::Affine now = read_matrix(car + 144);      // the Car's BodyMatrix and GeometryPosition: also of one that is not drawn, from its seat
        now.origin = read_vec3(car + 80);
        now = upright(now);
        static struct {
            u32 car = 0, step = 0;
            core::Affine place;
        } known[2];                                     // each player's a step ago
        auto &last = known[id - 1];
        const app::Before before = app::place_before(last.place, last.car == car ? g_frame_no - last.step : 0, now);
        last = {car, g_frame_no, now};
        for (const ReflectionFace face : {ReflectionFace::forward, ReflectionFace::right, ReflectionFace::back, ReflectionFace::left, ReflectionFace::up, ReflectionFace::down}) {
            render::View v;
            v.kind = render::ViewKind::reflection_face;
            v.face = face;
            v.player = static_cast<std::uint8_t>(id - 1);
            v.current = face_camera(now, face);
            v.cut = before.jumped;
            v.previous = v.cut ? v.current : face_camera(before.place, face);
            v.draws_effects = false;
            v.farthest = g_cfg.reflections == 2 ? 0 : kReflectionReach;
            track_seen(*track, v, 1, 0.5f);
            if (sky != world::kNone) v.instances.push_back({sky, 0});
            faces.push_back(std::move(v));
        }
    }
    frame.views.insert(frame.views.begin(), std::make_move_iterator(faces.begin()), std::make_move_iterator(faces.end()));
}

} // namespace game
