#include "app/orbit_guard.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

// What the picture is cut by, a little more than it is: half a metre before the camera, 33.6 degrees high, as wide as the screen makes it. The
// more is for what lies on the ground (MaterialClass::decal), up to 3 cm nearer than the ground itself: cut alone it would show a strip without it.
constexpr float kCut = 0.55f, kHalfHigh = 0.317f;
constexpr float kReach = 11;                            // metres from the car: the ring's largest radius and what the camera looks over
constexpr std::array<float, 3> kLookedAt = {0.5f, 0.9f, 1.3f};          // over the road, in the middle of the car
constexpr float kFlat = 0.15f, kCeiling = -0.3f;        // Face::up: what can be stood on; what is over one's head

bool meet(const core::Aabb &a, const core::Aabb &b)
{
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y && a.low.z <= b.high.z && b.low.z <= a.high.z;
}

// Where the line from + t * way goes through a face; below 0: it does not. Two neighbours meet without a gap.
float crossing(const SeenGround::Face &f, core::Vec3 from, core::Vec3 way)
{
    const core::Vec3 e1 = f[1] - f[0], e2 = f[2] - f[0], p = core::cross(way, e2);
    const float det = core::dot(e1, p);
    if (std::abs(det) < 1e-9f) return -1;
    const core::Vec3 s = from - f[0], q = core::cross(s, e1);
    const float u = core::dot(s, p) / det, v = core::dot(way, q) / det;
    constexpr float kEdge = -1e-4f;
    return u < kEdge || v < kEdge || u + v > 1 - kEdge ? -1 : core::dot(e2, q) / det;
}

core::Vec3 eye_of(const Orbit &o) { return {o.radius * std::cos(o.tilt), 0, o.radius * std::sin(o.tilt)}; }    // in the fan's space

float half_turn(float a) { return a - 2 * core::kPi * std::round(a / (2 * core::kPi)); }

float apart(const Orbit &a, const Orbit &b)             // metres, of two places at one turn
{
    return std::hypot((a.tilt - b.tilt) * std::max(a.radius, b.radius), a.radius - b.radius);
}

} // namespace

SeenGround::SeenGround(const world::TrackScene &scene)
{
    for (const world::Section &section : scene.sections) {
        if (section.number >= world::kFirstFarSection) continue;
        for (std::uint32_t i = section.first_instance; i < section.first_instance + section.instance_count; ++i) {
            if (i >= scene.in_place.size() || !scene.in_place[i]) continue;
            const world::Instance &instance = scene.instances[i];
            const world::Model &model = scene.assets[instance.model];
            if (model.lods.empty()) continue;
            const world::Mesh &mesh = scene.assets[model.lods.front().mesh];
            for (const world::Submesh &part : mesh.submeshes) {
                const world::MaterialClass kind = scene.assets[part.material].kind;
                if (world::is_blended(kind) || kind == world::MaterialClass::cutout || kind == world::MaterialClass::sky) continue;
                Piece piece{{}, static_cast<std::uint32_t>(corners_.size()), part.index_count};
                const std::uint32_t base = static_cast<std::uint32_t>(points_.size());
                for (std::uint32_t v = part.first_vertex; v < part.first_vertex + part.vertex_count; ++v) {
                    points_.push_back(instance.current.point(mesh.vertices[v].position));
                    piece.bounds.add(points_.back());
                }
                for (std::uint32_t k = part.first_index; k < part.first_index + part.index_count; ++k) corners_.push_back(base + mesh.indices[k] - part.first_vertex);
                pieces_.push_back(piece);
            }
        }
    }
    points_.shrink_to_fit(), corners_.shrink_to_fit(), pieces_.shrink_to_fit();
}

std::vector<SeenGround::Face> SeenGround::within(const core::Aabb &box) const
{
    std::vector<Face> found;
    for (const Piece &piece : pieces_) {
        if (!meet(piece.bounds, box)) continue;
        for (std::uint32_t i = piece.first; i + 2 < piece.first + piece.count; i += 3) {
            const Face face = {points_[corners_[i]], points_[corners_[i + 1]], points_[corners_[i + 2]]};
            core::Aabb own;
            for (const core::Vec3 p : face) own.add(p);
            if (meet(own, box)) found.push_back(face);
        }
    }
    return found;
}

void OrbitGuard::stand(const SeenGround &ground, const core::Affine &car)
{
    const core::Affine there = core::inverse(car);
    world_up_ = core::normalize(there.direction({0, 0, 1}));
    faces_.clear();
    fan_made_ = false;
    for (const SeenGround::Face &f : ground.within({car.origin - core::Vec3{kReach, kReach, kReach}, car.origin + core::Vec3{kReach, kReach, 30}})) {
        Face face;
        for (std::size_t i = 0; i < 3; ++i) face.at[i] = there.point(f[i]), face.box.add(face.at[i]);
        face.normal = core::normalize(core::cross(face.at[1] - face.at[0], face.at[2] - face.at[0]));
        if (face.normal == core::Vec3{}) continue;      // a line
        face.up = core::dot(face.normal, world_up_);
        faces_.push_back(face);
    }
}

void OrbitGuard::screen(float wide)
{
    const float half_wide = kHalfHigh * wide;
    if (half_wide == half_wide_) return;
    half_wide_ = half_wide;
    fan_made_ = false;
}

void OrbitGuard::look(float turn)
{
    if (fan_made_ && fan_turn_ == turn) return;
    fan_made_ = true, fan_turn_ = turn;
    fan_.clear();
    const core::Affine back = core::rotation_z(-turn);
    fan_up_ = back.direction(world_up_);
    const float aside = kCut * half_wide_;
    for (const Face &f : faces_) {
        Face face = f;
        face.box = {};
        for (core::Vec3 &p : face.at) p = back.point(p), face.box.add(p);
        if (face.box.low.y > aside || face.box.high.y < -aside || face.box.high.x < -aside) continue;
        face.normal = back.direction(f.normal);
        fan_.push_back(face);
    }
}

// What of the ground is met from its front on the way from the car may have the camera behind it: under a slope, outside a tunnel. Beyond a
// low wall or a ridge it is in the open again: it has come out of it, or there is ground under it, and none over it.
bool OrbitGuard::behind(core::Vec3 eye) const
{
    for (const float height : kLookedAt) {
        const core::Vec3 from{0, 0, height}, way = eye - from;
        core::Aabb box;
        box.add(from), box.add(eye);
        float last = -1;
        bool inside = false, entered = false;
        for (const Face &f : fan_) {
            if (!meet(f.box, box)) continue;
            const float t = crossing(f.at, from, way);
            if (t < 0 || t > 1) continue;
            const bool enters = core::dot(f.normal, way) < 0;
            if (enters && f.up < kCeiling) return true;                         // up through the ceiling
            entered |= enters;
            if (t > last + 1e-3f) last = t, inside = enters;
            else if (t > last - 1e-3f) inside = inside && enters, last = std::max(last, t);     // a wall with two sides
        }
        if (!entered) continue;
        if (const Between here = around(eye); here.covered || (inside && !here.stands)) return true;
    }
    return false;
}

OrbitGuard::Between OrbitGuard::around(core::Vec3 eye) const
{
    const core::Vec3 at = core::rotation_z(fan_turn_).point(eye);
    constexpr float kUp = 25, kDown = 6;
    core::Aabb box;
    box.add(at - world_up_ * kDown), box.add(at + world_up_ * kUp);
    float over = kUp;
    Between here;
    for (const Face &f : faces_) {
        if (std::abs(f.up) < kFlat || !meet(f.box, box)) continue;
        const float t = crossing(f.at, at - world_up_ * kDown, world_up_) - kDown;      // metres over the camera
        if (t < -kDown || t > over) continue;
        if (t > 0) over = t, here.covered = f.up > 0;
        else here.stands |= f.up > 0;
    }
    return here;
}

// The ground comes nearer to the camera than what the picture is cut by: one would see through it there.
bool OrbitGuard::cut(const Orbit &o, core::Vec3 eye) const
{
    const float c = std::cos(o.tilt), s = std::sin(o.tilt);
    const core::Vec3 middle = eye - core::Vec3{c, 0, s} * kCut, up = core::Vec3{-s, 0, c} * (kCut * kHalfHigh), side{0, kCut * half_wide_, 0};
    const std::array<core::Vec3, 4> corner = {middle + up + side, middle + up - side, middle - up - side, middle - up + side};
    core::Aabb box;
    box.add(eye);
    for (const core::Vec3 p : corner) box.add(p);
    for (const Face &f : fan_) {
        if (!meet(f.box, box)) continue;
        const auto through = [&](core::Vec3 from, core::Vec3 to) {
            const float t = crossing(f.at, from, to - from);
            return t >= 0 && t <= 1;
        };
        for (std::size_t i = 0; i < 4; ++i)
            if (through(eye, corner[i]) || through(corner[i], corner[(i + 1) % 4])) return true;
        if (through(corner[0], corner[2]) || through(corner[1], corner[3])) return true;
    }
    return false;
}

bool OrbitGuard::clear(const Orbit &o)
{
    look(o.turn);
    const core::Vec3 eye = eye_of(o);
    return !cut(o, eye) && !behind(eye);
}

// Up along the ring or nearer to the car, whichever is the shorter way; both where neither is enough.
Orbit OrbitGuard::nearest_clear(const Orbit &o)
{
    if (clear(o)) return o;
    constexpr float kStep = 0.1f;                       // metres
    const auto moved = [&](bool up, float way) { return up ? Orbit{o.turn, o.tilt + way / o.radius, o.radius} : Orbit{o.turn, o.tilt, o.radius - way}; };
    const auto allowed = [](const Orbit &p) { return p.tilt <= kHighest && p.radius >= kNearest; };
    for (int i = 1;; ++i) {
        const float way = kStep * static_cast<float>(i);
        const std::array<bool, 2> can = {allowed(moved(false, way)), allowed(moved(true, way))};
        if (!can[0] && !can[1]) break;
        for (const bool up : {true, false}) {
            if (!can[up] || !clear(moved(up, way))) continue;
            float shut = way - kStep, open = way;
            for (int k = 0; k < 7; ++k) {
                const float half = (shut + open) / 2;
                (clear(moved(up, half)) ? open : shut) = half;
            }
            return moved(up, open);
        }
    }
    Orbit best = o;
    float least = 1e9f;
    for (float radius = o.radius; radius >= kNearest; radius = radius > kNearest ? std::max(radius - 1, kNearest) : 0)
        for (float tilt = o.tilt; tilt < kHighest; tilt += 4 * core::kDegree) {
            const Orbit p{o.turn, tilt, radius};
            if (const float way = apart(o, p); way < least && clear(p)) least = way, best = p;
        }
    return best;
}

Orbit OrbitGuard::keep(Orbit asked, bool tilted, bool zoomed)
{
    if (fresh_) {
        fresh_ = false;
        wish_ = asked;
        shown_ = nearest_clear(asked);
    } else {
        const float turned = half_turn(asked.turn - shown_.turn), raised = asked.tilt - shown_.tilt, out = asked.radius - shown_.radius;
        const float moved = std::abs(turned) * shown_.radius + std::abs(raised) * shown_.radius + std::abs(out);
        if (moved < 1e-4f) return shown_;
        wish_ = {asked.turn, std::clamp(tilted ? asked.tilt : wish_.tilt + raised, kLowest, kHighest), std::clamp(zoomed ? asked.radius : wish_.radius + out, kNearest, kFarthest)};
        const Orbit best = nearest_clear(wish_);
        if (const float way = apart(asked, best); way <= moved) shown_ = best;
        else {
            const float part = moved / way;             // no faster than the player moves it himself
            shown_ = nearest_clear({asked.turn, core::lerp(asked.tilt, best.tilt, part), core::lerp(asked.radius, best.radius, part)});
        }
    }
    if (shown_.tilt != asked.tilt) shown_.tilt = std::ceil(shown_.tilt / kAngleStep - 1e-2f) * kAngleStep;
    return shown_;
}

} // namespace app
