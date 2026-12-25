#include "game/lamps.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "app/light_rules.h"
#include "game/game.h"
#include "game/old_file.h"
#include "memwatch.h"
#include "track_roofs.h"                                // kTrackRoofs

// A lamp's shadow is there only under a roof: out under the sky the day lights the road a thousand times as much as a lamp does. And the
// sun's is there only where there is no roof. What counts is what is straight over the car, not what stands between it and the sun: a hill
// beside the road is no roof. The game keeps the track's ground, walls and ceilings about each car (the Car's TopologyCoordinate), and
// those are asked, at five places under the car. One track draws a cave its ground does not have: kTrackRoofs has that.
namespace game {
namespace {

using core::Vec3;

constexpr float kNear = 8, kFar = 20;                   // metres: all of a lamp's light, none of it (shadow_lamps.frag)
constexpr float kRoofLeast = 2.5f, kRoofMost = 60;      // metres over the ground
constexpr float kRoofLamp = 5;                          // a lamp so near across the ground, over the place, stands in for a roof
constexpr float kRise = 0.25f;                          // the ground may be so much higher for each metre from the car
constexpr float kEase = 0.1f;                           // of the way to what is found now, each frame: a sixth of a second

struct Triangle {
    Vec3 a, b, c;
};
struct TunnelLamps {
    world::LibraryId of;                                // the track they are of, and what tells it from one with the same number
    const void *flares = nullptr;
    std::size_t count = 0;
    std::vector<Vec3> lamps;
    std::vector<Triangle> roofs;
} g_tunnels;

struct Eased {
    float roofed = 0;
    u32 frame = 0;
};
std::unordered_map<u32, Eased> g_eased;                 // by CarRenderInfo and which of its places it is

bool names_a_tunnel(std::string_view name)
{
    std::string low;
    for (const char ch : name) low += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return low.find("unnel") != std::string::npos;
}

const TunnelLamps &tunnels_of(const Track &track)
{
    const std::size_t count = track.scene.flares.size() * 65536 + track.scene.lights.size();
    if (g_tunnels.of == track.library && g_tunnels.flares == track.scene.flares.data() && g_tunnels.count == count) return g_tunnels;
    g_tunnels = {track.library, track.scene.flares.data(), count, {}, {}};
    for (const world::LightFlare &f : track.scene.flares)
        if (names_a_tunnel(f.name)) g_tunnels.lamps.push_back(f.position);
    if (g_tunnels.lamps.empty())
        for (const world::TrackLight &l : track.scene.lights)
            if (l.kind == world::TrackLightKind::lamp && names_a_tunnel(l.name)) g_tunnels.lamps.push_back(l.position);
    for (int k = 0; k < kTrackRoofSets; ++k) {
        const TrackRoof &set = kTrackRoofs[k];
        const Vec3 mark{set.lamp[0], set.lamp[1], set.lamp[2]};
        if (std::none_of(g_tunnels.lamps.begin(), g_tunnels.lamps.end(), [&](Vec3 l) { return core::length(l - mark) < 0.5f; })) continue;
        for (int t = 0; t < set.triangles; ++t) {
            const float *v = set.corners + t * 9;
            g_tunnels.roofs.push_back({{v[0], v[1], v[2]}, {v[3], v[4], v[5]}, {v[6], v[7], v[8]}});
        }
    }
    return g_tunnels;
}

// The height of a flat piece over a place, if it is over or under it at all.
std::optional<float> height_at(const Vec3 *corner, int corners, float x, float y)
{
    bool left = true, right = true;
    for (int i = 0; i < corners; ++i) {
        const Vec3 a = corner[i], b = corner[(i + 1) % corners];
        const float side = (b.y - a.y) * (x - a.x) - (b.x - a.x) * (y - a.y);
        left = left && side <= 0, right = right && side >= 0;
    }
    if (!left && !right) return {};
    const Vec3 n = core::cross(corner[1] - corner[0], corner[2] - corner[0]);
    if (std::abs(n.z) <= 0.05f * core::length(n)) return {};
    return corner[0].z - (n.x * (x - corner[0].x) + n.y * (y - corner[0].y)) / n.z;
}

// What the game knows of the track about one car.
class Surroundings {
public:
    Surroundings(const TunnelLamps &tunnels, u32 car, Vec3 drawn_at) : tunnels_(tunnels)
    {
        const auto there = [](u32 a, u32 size) { return in_game_memory(a, size) && (a & 3) == 0; };
        constexpr u32 kTopology = 1312, kList = 32, kAll = 672, kGround = 676, kWalls = 680, kOver = 684, kMost = 160;
        if (!there(car, kTopology + 692)) return;
        const u32 at = car + kTopology, all = LW(at + kAll), ground = LW(at + kGround), walls = LW(at + kWalls), over = LW(at + kOver);
        if (all == 0 || all > kMost || ground > all || walls > all || ground + walls + over != all) return;
        place_ = read_vec3(car + 96);
        if (!(core::length(place_ - drawn_at) < 5)) return;                    // a scene shows it elsewhere
        for (u32 i = 0; i < all; ++i) {
            const u32 p = LW(at + kList + i * 4);
            if (!there(p, 128)) return;
            Piece piece;
            piece.corners = *reinterpret_cast<const s8 *>(host(p + 9)) == 4 ? 4 : 3;
            for (int k = 0; k < piece.corners; ++k) piece.corner[k] = read_vec3(p + 48 + static_cast<u32>(k) * 16);
            if (i < ground) ground_.push_back(piece);
            if (i < ground || i >= ground + walls) over_.push_back(piece);
        }
        no_ceilings_ = over == 0;
        known_ = true;
    }
    bool known() const { return known_; }
    Vec3 place() const { return place_; }
    // The road under a place: the highest that is not over the car.
    std::optional<float> floor(float x, float y) const
    {
        std::optional<float> out;
        const float most = place_.z + 1 + kRise * std::hypot(x - place_.x, y - place_.y);
        for (const Piece &p : ground_)
            if (const auto z = height_at(p.corner, p.corners, x, y); z && *z < most && (!out || *z > *out)) out = z;
        return out;
    }
    // lamps: one right over the place counts too, if the game knows no ceilings here
    bool roofed(float x, float y, float floor, bool lamps) const
    {
        const auto is_roof = [floor](float z) { return z >= floor + kRoofLeast && z <= floor + kRoofMost; };
        for (const Piece &p : over_)
            if (const auto z = height_at(p.corner, p.corners, x, y); z && is_roof(*z)) return true;
        for (const Triangle &t : tunnels_.roofs)
            if (const auto z = height_at(&t.a, 3, x, y); z && is_roof(*z)) return true;
        if (lamps && no_ceilings_)
            for (const Vec3 l : tunnels_.lamps)
                if (std::hypot(l.x - x, l.y - y) < kRoofLamp && l.z >= floor + kRoofLeast && l.z <= floor + 12) return true;
        return false;
    }

private:
    struct Piece {
        Vec3 corner[4];
        int corners = 3;
    };
    const TunnelLamps &tunnels_;
    std::vector<Piece> ground_, over_;                  // over_: all that can be a roof, the ground of a bridge too
    Vec3 place_;
    bool known_ = false, no_ceilings_ = false;
};

// How much of the car is under a roof. Nothing: not known.
std::optional<float> roofed_part(const Surroundings &about, const core::Affine &car)
{
    const auto level = [](Vec3 v) { return core::length(Vec3{v.x, v.y, 0}) > 1e-3f ? core::normalize(Vec3{v.x, v.y, 0}) : Vec3{}; };
    const Vec3 x = level(car.x) * 2.0f, y = level(car.y) * 2.0f, at = about.place();
    int places = 0, roofed = 0;
    for (const Vec3 step : {Vec3{}, x, -x, y, -y}) {
        const Vec3 p = at + step;
        const auto floor = about.floor(p.x, p.y);
        if (!floor) continue;
        ++places;
        roofed += about.roofed(p.x, p.y, *floor, true);
    }
    if (places == 0) return {};
    return static_cast<float>(roofed) / static_cast<float>(places);
}

// Where the lamp's shadow comes out from under the roof: the first place behind the car that has none.
core::Vec4 roof_edge(const Surroundings &about, Vec3 middle, Vec3 lamp)
{
    constexpr core::Vec4 kNowhere{0, 0, 0, 1};
    const Vec3 across{middle.x - lamp.x, middle.y - lamp.y, 0};
    const auto here = about.floor(middle.x, middle.y);
    if (core::length(across) < 0.5f || !here || !about.roofed(middle.x, middle.y, *here, false)) return kNowhere;
    const Vec3 way = core::normalize(across);
    enum class Over { unknown, sky, roof };
    const auto over = [&](float t) {
        const float x = middle.x + way.x * t, y = middle.y + way.y * t;
        const auto floor = about.floor(x, y);
        return !floor ? Over::unknown : about.roofed(x, y, *floor, false) ? Over::roof : Over::sky;
    };
    float roof = 0, sky = -1;
    for (float t = 1; t <= 14 && sky < 0; t += 1) {
        const Over o = over(t);
        if (o == Over::sky) sky = t;
        if (o == Over::roof) roof = t;
    }
    if (sky < 0) return kNowhere;
    for (int i = 0; i < 4; ++i) {
        const float t = (roof + sky) / 2;
        (over(t) == Over::sky ? sky : roof) = t;
    }
    return core::vec4(way, core::dot(way, middle + way * ((roof + sky) / 2)));
}

float eased(u32 which, float now)
{
    if (g_frame_no % 600 == 0) std::erase_if(g_eased, [](const auto &e) { return g_frame_no - e.second.frame > 300; });
    const auto [at, fresh] = g_eased.try_emplace(which, Eased{now, g_frame_no});
    Eased &e = at->second;
    if (!fresh && g_frame_no - e.frame > 30) e.roofed = now;
    else if (!fresh) e.roofed += (now - e.roofed) * (1 - std::pow(1 - kEase, static_cast<float>(g_frame_no - e.frame)));
    e.frame = g_frame_no;
    return e.roofed;
}

// What it was a moment ago, if it was known.
std::optional<float> eased_before(u32 which)
{
    const auto at = g_eased.find(which);
    if (at == g_eased.end() || g_frame_no - at->second.frame > 30) return {};
    return at->second.roofed;
}

} // namespace

void tunnel_over_car(const Track &track, u32 info, int slot, float sunlight, render::Shadow &shadow)
{
    const TunnelLamps &tunnels = tunnels_of(track);
    if (tunnels.lamps.empty()) return;
    const Vec3 middle = shadow.current.point(shadow.bounds.center());
    // the ones that give the car the most light, and the next one after them
    constexpr std::size_t kLamps = std::tuple_size_v<decltype(render::Shadow::lamps)>;
    struct Near {
        const Vec3 *lamp = nullptr;
        float light = 0;
    };
    std::array<Near, kLamps + 1> best{};
    float nearest = 1e9f;
    for (const Vec3 &l : tunnels.lamps) {
        const float away = core::length(middle - l);
        nearest = std::min(nearest, away);
        if (away >= kFar) continue;
        const float t = std::clamp((away - kNear) / (kFar - kNear), 0.0f, 1.0f), light = (1 - t * t * (3 - 2 * t)) / std::max(away * away, 9.0f);
        const auto after = std::find_if(best.begin(), best.end(), [light](const Near &n) { return light > n.light; });
        if (after == best.end()) continue;
        std::move_backward(after, best.end() - 1, best.end());
        *after = {&l, light};
    }
    if (!best[0].lamp && app::sun_in_tunnel(1, 1, nearest) == 1) return;          // no tunnel is near
    const Surroundings about(tunnels, LW(info), shadow.current.origin);
    const u32 which = info + static_cast<u32>(slot);
    const auto part = about.known() ? roofed_part(about, shadow.current) : std::nullopt;
    const auto roofed = part ? std::optional(eased(which, *part)) : eased_before(which);
    shadow.strength = app::sun_in_tunnel(shadow.strength, roofed ? *roofed : app::roofed_by_light(sunlight), nearest);
    shadow.roofed = roofed.value_or(1);
    if (!best[0].lamp || shadow.roofed <= 0.01f) return;
    const float size = core::length(shadow.bounds.half_size());
    for (std::size_t k = 0; k < kLamps && best[k].lamp; ++k) {
        // A lamp is as much there as its light is more than the next one's, which comes into its place when they are equal; and it goes as it
        // comes so near that it is all but inside the car.
        const float away = core::length(middle - *best[k].lamp), near = std::clamp((away - size * 1.15f) / (size * 0.25f), 0.0f, 1.0f);
        const float there = (best[k].light - best[kLamps].light) / best[k].light * near * near * (3 - 2 * near);
        if (there <= 0.02f) continue;
        render::ShadowLamp &l = shadow.lamps[shadow.lamp_count++];
        l.position = *best[k].lamp;
        l.part = there;
        if (about.known()) l.ends = roof_edge(about, middle, l.position);
    }
}

} // namespace game
