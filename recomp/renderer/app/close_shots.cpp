#include "app/close_shots.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

namespace app {
namespace {

constexpr float kRoom = 0.8f;                           // metres from the eye to a wall: the picture's corners are 0.75 away at the near plane
constexpr float kOverRoof = 0.55f;                      // and down to a roof or the ground, the eye looking down
constexpr float kLiftable = 0.9f;                       // a roof is passed over if that is enough, else the eye goes to the car
constexpr float kSight = 1.2f;                          // seconds the camera sees ahead
constexpr float kLook = 0.1f;                           // between two looks at the most,
constexpr float kStride = 1.2f;                         // and metres: a gate across the road is thin
constexpr float kEarly = 0.15f;                         // it is there so much before it has to be
constexpr float kNoFar = std::numeric_limits<float>::infinity();

core::Vec2 flat(core::Vec3 v) { return {v.x, v.y}; }
core::Vec2 leftwards(core::Vec2 v) { return {-v.y, v.x}; }

core::Vec3 on_curve(const std::vector<core::Vec3> &corners, float at)
{
    if (corners.empty()) return {};
    const int last = static_cast<int>(corners.size()) - 1;
    at = std::clamp(at, 0.0f, static_cast<float>(last));
    const int from = static_cast<int>(at);
    const float t = at - static_cast<float>(from);
    const auto corner = [&](int i) { return corners[static_cast<std::size_t>(std::clamp(i, 0, last))]; };
    const core::Vec3 a = corner(from - 1), b = corner(from), c = corner(from + 1), d = corner(from + 2);
    return b + ((c - a) * t + (a * 2.0f - b * 5.0f + c * 4.0f - d) * (t * t) + (b * 3.0f - a - c * 3.0f + d) * (t * t * t)) * 0.5f;
}

core::Vec3 mirror(core::Vec3 v) { return {v.x, -v.y, v.z}; }

// The way there with the car's nose up or down as the road goes, and level from side to side.
core::Affine level(core::Vec3 ahead)
{
    core::Affine a;
    a.x = core::normalize(ahead);
    a.y = core::normalize(core::cross({0, 0, 1}, a.x));
    a.z = core::cross(a.x, a.y);
    return a;
}

// How much of the way from `from` along `way` can be gone until something comes nearer than `room` to the line a-b. 1: all of it.
float until_wall(core::Vec2 from, core::Vec2 way, core::Vec2 a, core::Vec2 b, float room)
{
    const core::Vec2 side = b - a, off = from - a;
    const float size = core::length(side), length = core::length(way);
    if (!(length > 0)) return 1;
    const float along = size > 0 ? std::clamp(core::dot(off, side) / (size * size), 0.0f, 1.0f) : 0;
    const core::Vec2 out = off - side * along;
    if (core::length(out) < room) return core::dot(out, way) >= 0 ? 1.0f : 0.0f;               // beside it already: only away from it
    float first = 1;
    if (size > 0) {
        const core::Vec2 across = leftwards(side * (1 / size));
        const float now = core::dot(off, across), speed = core::dot(way, across);
        if (speed != 0) {
            const float s = ((now > 0 ? room : -room) - now) / speed, at = core::dot(off + way * s, side) / (size * size);
            if (s >= 0 && s < first && at >= 0 && at <= 1) first = s;
        }
    }
    for (const core::Vec2 end : {a, b}) {
        const core::Vec2 to = from - end;
        const float m = core::dot(way, way), h = core::dot(to, way), k = core::dot(to, to) - room * room, root = h * h - m * k;
        if (root < 0 || h >= 0) continue;
        if (const float s = (-h - std::sqrt(root)) / m; s >= 0 && s < first) first = s;
    }
    return first;
}

// The same for a car's outline, and the part of the way at which it is left again; the part from 0 on that lies inside does not count.
float until_car(core::Vec2 from, core::Vec2 way, const ShotCar &car, const core::Affine &pose, float room)
{
    const core::Vec2 ahead = flat(pose.x), left = leftwards(ahead), off = from - flat(pose.origin);
    const float start[2] = {core::dot(off, ahead), core::dot(off, left)}, step[2] = {core::dot(way, ahead), core::dot(way, left)};
    const float half[2] = {car.half_length + room, car.half_width + room};
    float in = -kNoFar, out = kNoFar;
    for (int k = 0; k < 2; ++k) {
        if (step[k] == 0) {
            if (std::abs(start[k]) >= half[k]) return 1;
            continue;
        }
        const float a = (-half[k] - start[k]) / step[k], b = (half[k] - start[k]) / step[k];
        in = std::max(in, std::min(a, b)), out = std::min(out, std::max(a, b));
    }
    if (in >= out || out <= 0 || in >= 1) return 1;
    return in > 0 ? in : room > 0 ? until_car(from, way, car, pose, 0) : 0;
}

// How much of the way from the middle of a car goes through its own outline.
float leaves_car(core::Vec2 way, const ShotCar &car, const core::Affine &pose, float room)
{
    const core::Vec2 ahead = flat(pose.x), left = leftwards(ahead);
    const float x = std::abs(core::dot(way, ahead)), y = std::abs(core::dot(way, left));
    return std::min(x > 0 ? (car.half_length + room) / x : kNoFar, y > 0 ? (car.half_width + room) / y : kNoFar);
}

// The highest ground at a place that is not over the eye.
float ground_under(const ShotSurroundings &around, core::Vec3 eye)
{
    float best = -kNoFar;
    for (const std::array<core::Vec3, 3> &p : around.ground) {
        if (std::max({p[0].x, p[1].x, p[2].x}) < eye.x || std::min({p[0].x, p[1].x, p[2].x}) > eye.x) continue;
        if (std::max({p[0].y, p[1].y, p[2].y}) < eye.y || std::min({p[0].y, p[1].y, p[2].y}) > eye.y) continue;
        const auto side = [&](core::Vec3 a, core::Vec3 b) { return (b.x - a.x) * (eye.y - a.y) - (b.y - a.y) * (eye.x - a.x); };
        const float a = side(p[0], p[1]), b = side(p[1], p[2]), c = side(p[2], p[0]);
        if ((a < 0 || b < 0 || c < 0) && (a > 0 || b > 0 || c > 0)) continue;
        const core::Vec3 n = core::cross(p[1] - p[0], p[2] - p[0]);
        if (n.z == 0) continue;
        const float z = p[0].z - (n.x * (eye.x - p[0].x) + n.y * (eye.y - p[0].y)) / n.z;
        if (z < eye.z + 1 && z > best) best = z;
    }
    return best;
}

struct Need {
    float reach = 1;                                    // no more of the way than this
    float lift = 0;                                     // metres it has to be higher there
};

constexpr float kReach = 8;                             // metres: no shot is as far from its car

// The walls and the ground near a place.
ShotSurroundings standing_near(const ShotSurroundings &around, core::Vec3 place, float reach)
{
    ShotSurroundings out;
    const auto apart = [reach](float low, float high, float at) { return low > at + reach || high < at - reach; };
    for (const ShotWall &w : around.walls)
        if (!apart(std::min(w.a.x, w.b.x), std::max(w.a.x, w.b.x), place.x) && !apart(std::min(w.a.y, w.b.y), std::max(w.a.y, w.b.y), place.y)) out.walls.push_back(w);
    for (const std::array<core::Vec3, 3> &p : around.ground)
        if (!apart(std::min({p[0].x, p[1].x, p[2].x}), std::max({p[0].x, p[1].x, p[2].x}), place.x) &&
            !apart(std::min({p[0].y, p[1].y, p[2].y}), std::max({p[0].y, p[1].y, p[2].y}), place.y)) out.ground.push_back(p);
    return out;
}

// What a camera needs that wants to be at `eye` by the car standing at `pose`. `others`: where they have gone meanwhile.
Need need_at(const ShotCar &car, const core::Affine &pose, core::Vec3 eye, const ShotSurroundings &around, std::span<const core::Affine> others, float room)
{
    Need need;
    const core::Vec2 from = flat(pose.origin), way = flat(eye) - from;
    for (const ShotWall &w : around.walls)
        if (w.low < eye.z + 0.3f && w.high > eye.z - kOverRoof) need.reach = std::min(need.reach, until_wall(from, way, w.a, w.b, room));
    float roof = -kNoFar;
    for (std::size_t i = 0; i < around.cars.size(); ++i) {
        const ShotCar &other = around.cars[i];
        const float top = others[i].origin.z + other.height, over = top + kOverRoof - eye.z;
        if (over <= 0 || others[i].origin.z > eye.z) continue;
        const float until = until_car(from, way, other, others[i], room);
        if (until >= need.reach) continue;
        if (over <= kLiftable) roof = std::max(roof, top);
        else need.reach = until;
    }
    core::Vec3 there = eye;
    there.x = from.x + way.x * need.reach, there.y = from.y + way.y * need.reach;
    need.lift = std::max({0.0f, roof + kOverRoof - eye.z, ground_under(around, there) + kOverRoof - eye.z});
    // over its own roof as it comes to the car, not all at once
    constexpr float kRises = 0.4f;
    const float inside = (leaves_car(way, car, pose, room) - need.reach) * core::length(way) / kRises;
    if (inside > 0) need.lift = std::max(need.lift, (pose.origin.z + car.height + kOverRoof - eye.z) * std::min(inside, 1.0f));
    return need;
}

// What stands and drives about the car, look by look: the other cars are longer by how far they come between two looks.
class Ahead {
public:
    Ahead(const RoadLoop &way, const ShotCar &car, const ShotSurroundings &around, float slowing)
        : between_looks(std::min(kLook, kStride / std::max(core::length(car.speed), 1.0f))), car_(car), all_(around), mine_(way, car, slowing)
    {
        for (const ShotCar &c : around.cars) {
            others_.emplace_back(way, c, 0.0f);
            come_nearer_.push_back(core::length(c.speed - car.speed) * between_looks / 2);
        }
    }
    const float between_looks;                          // seconds

    core::Affine pose(float seconds) const { return mine_.at(seconds); }

    // What eyes in the car's own space need at a moment. `pose`: where the car is then. The moments come one after another.
    std::vector<Need> look(float seconds, const core::Affine &pose, float room, bool with_cars, std::span<const core::Vec3> eyes)
    {
        constexpr float kPart = 30;                     // metres of the way whose walls are sorted out at once
        if (part_.empty() || core::length(flat(pose.origin) - flat(part_at_)) > kPart) part_ = {standing_near(all_, pose.origin, kReach + kPart)}, part_at_ = pose.origin;
        ShotSurroundings here = standing_near(part_.front(), pose.origin, kReach);
        std::vector<core::Affine> places;
        for (std::size_t i = 0; with_cars && i < others_.size(); ++i) {
            const core::Affine there = others_[i].at(seconds);
            const float size = all_.cars[i].half_length + kReach;
            if (std::abs(there.origin.x - pose.origin.x) > size || std::abs(there.origin.y - pose.origin.y) > size) continue;
            here.cars.push_back(all_.cars[i]), places.push_back(there);
            if (seconds > 0) here.cars.back().half_length += come_nearer_[i];
        }
        std::vector<Need> needs;
        for (const core::Vec3 eye : eyes) needs.push_back(need_at(car_, pose, pose.point(eye), here, places, room));
        return needs;
    }

private:
    const ShotCar &car_;
    const ShotSurroundings &all_;
    CarsAhead mine_;
    std::vector<CarsAhead> others_;
    std::vector<float> come_nearer_;
    std::vector<ShotSurroundings> part_;                // one, or none yet
    core::Vec3 part_at_;
};

} // namespace

core::Vec3 CloseShot::eye_at(float seconds) const { return on_curve(eye, seconds * eye_pace); }
core::Vec3 CloseShot::look_at(float seconds) const { return on_curve(look, seconds * look_pace); }

CloseShot mirrored(const CloseShot &shot)
{
    CloseShot out = shot;
    for (core::Vec3 &v : out.eye) v = mirror(v);
    for (core::Vec3 &v : out.look) v = mirror(v);
    return out;
}

void ShotSurroundings::add(const std::array<core::Vec3, 3> &piece, bool wall, bool endless_up)
{
    if (!wall) {
        ground.push_back(piece);
        return;
    }
    // from above an upright piece is its longest side
    int first = 0;
    float longest = -1;
    for (int i = 0; i < 3; ++i) {
        const float side = core::length(flat(piece[static_cast<std::size_t>((i + 1) % 3)]) - flat(piece[static_cast<std::size_t>(i)]));
        if (side > longest) longest = side, first = i;
    }
    const auto [low, high] = std::minmax({piece[0].z, piece[1].z, piece[2].z});
    walls.push_back({flat(piece[static_cast<std::size_t>(first)]), flat(piece[static_cast<std::size_t>((first + 1) % 3)]), low, endless_up ? kNoFar : high});
}

CarsAhead::CarsAhead(const RoadLoop &way, const ShotCar &car, float slowing) : way_(way), now_(car.pose), straight_(car.speed), slowing_(slowing)
{
    constexpr float kOnTheWay = 25, kStands = 2;
    if (way.empty()) return;
    spot_ = way.nearest(car.pose.origin);
    const RoadLoop::Place there = way.at(spot_.at);
    if (spot_.at < 0 || spot_.at > way.length() || std::abs(spot_.beside) > kOnTheWay || core::length(flat(car.speed)) < kStands) return;
    along_ = true;
    const core::Vec2 ahead{std::cos(there.heading), std::sin(there.heading)};
    // on the inside of a bend the same speed goes further along the way
    pace_ = core::dot(flat(car.speed), ahead) / std::max(1 - there.curvature * spot_.beside, 0.3f);
    drift_ = core::dot(flat(car.speed), leftwards(ahead));
    turned_ = std::remainder(std::atan2(car.pose.x.y, car.pose.x.x) - there.heading, 2 * core::kPi);
    above_ = car.pose.origin.z - there.position.z;
}

core::Affine CarsAhead::at(float seconds) const
{
    core::Affine out = now_;
    const float speed = along_ ? std::abs(pace_) : core::length(straight_);
    const float brakes = slowing_ > 0 ? std::min(seconds, speed / slowing_) : 0, gone = speed * (slowing_ > 0 ? brakes : seconds) - slowing_ * brakes * brakes / 2;
    if (!along_) {
        if (speed > 0) out.origin += straight_ * (gone / speed);
        return out;
    }
    const RoadLoop::Place there = way_.at(spot_.at + (pace_ < 0 ? -gone : gone));
    const core::Vec3 left{-std::sin(there.heading), std::cos(there.heading), 0};
    // it goes on sideways too, and soon no more
    constexpr float kDrifts = 0.8f;
    out.origin = there.position + left * (spot_.beside + drift_ * kDrifts * (1 - std::exp(-seconds / kDrifts))) + core::Vec3{0, 0, above_};
    // which way it faces: as now, and soon as the road
    constexpr float kStraightens = 0.6f;
    const float backwards = std::abs(turned_) > core::kPi / 2 ? core::kPi : 0;
    const float turned = std::remainder(turned_ - backwards, 2 * core::kPi) * std::exp(-seconds / kStraightens) + backwards;
    const core::Vec3 further = way_.at(spot_.at + (pace_ < 0 ? -gone : gone) + 4).position - there.position;
    const float slope = further.z / std::max(core::length(flat(further)), 0.1f) * (backwards > 0 ? -1.0f : 1.0f);
    const core::Affine turn = level({std::cos(there.heading + turned), std::sin(there.heading + turned), slope});
    out.x = turn.x, out.y = turn.y, out.z = turn.z;
    return out;
}

int choose_shot(std::span<const CloseShot> shots, const RoadLoop &way, const ShotCar &car, const ShotSurroundings &around, float slowing, float seconds, float dice)
{
    constexpr float kCarsKnown = 2.5f;                  // seconds: what the others do later nobody knows
    constexpr float kMoreRoom = 0.35f;                  // the car may go a little otherwise
    constexpr float kLeastReach = 0.9f, kMostLift = 0.5f;
    Ahead ahead(way, car, around, slowing);
    std::vector<char> clear(shots.size(), 1), passable(shots.size(), 1);
    std::vector<core::Vec3> eyes(shots.size());
    for (float t = 0; t <= seconds; t += ahead.between_looks) {
        for (std::size_t i = 0; i < shots.size(); ++i) eyes[i] = shots[i].eye_at(t);
        const std::vector<Need> needs = ahead.look(t, ahead.pose(t), kRoom + kMoreRoom, t <= kCarsKnown, eyes);
        for (std::size_t i = 0; i < shots.size(); ++i) {
            if (needs[i].reach < 1 || needs[i].lift > 0.1f) clear[i] = 0;
            if (needs[i].reach < kLeastReach || needs[i].lift > kMostLift) passable[i] = 0;
        }
    }
    for (const std::vector<char> *kind : {&clear, &passable}) {
        const auto count = std::count(kind->begin(), kind->end(), 1);
        if (count == 0) continue;
        auto left = std::min(static_cast<std::ptrdiff_t>(std::clamp(dice, 0.0f, 1.0f) * static_cast<float>(count)), count - 1);
        for (std::size_t i = 0; i < shots.size(); ++i)
            if ((*kind)[i] && left-- == 0) return static_cast<int>(i);
    }
    return -1;
}

void CloseCamera::begin(const CloseShot &shot, const ShotCar &car)
{
    shot_ = shot;
    turn_ = car.pose;
    time_ = 0;
    reach_ = 1, reach_speed_ = 0, lift_ = 0, lift_speed_ = 0;
    first_ = true;
}

CloseCamera::View CloseCamera::step(const RoadLoop &way, const ShotCar &car, const ShotSurroundings &around, float slowing, float seconds)
{
    constexpr float kTurns = 0.12f, kLeans = 0.3f;      // seconds: how late it goes after the car's turning, and after its nose
    constexpr float kIn = 0.7f, kOut = 0.35f;           // parts of the way a second, to the car and back
    constexpr float kUp = 1.2f, kDown = 0.6f;           // metres a second
    constexpr float kHurries = 6;                       // how fast a speed is taken on, a second

    const float heading = std::atan2(car.pose.x.y, car.pose.x.x), was = std::atan2(turn_.x.y, turn_.x.x);
    const float turned = was + std::remainder(heading - was, 2 * core::kPi) * (first_ ? 1.0f : 1 - std::exp(-seconds / kTurns));
    const auto slope_of = [](core::Vec3 v) { return v.z / std::max(core::length(flat(v)), 0.1f); };
    const float slope = core::lerp(slope_of(turn_.x), slope_of(car.pose.x), first_ ? 1.0f : 1 - std::exp(-seconds / kLeans));
    turn_ = level({std::cos(turned), std::sin(turned), slope});
    turn_.origin = car.pose.origin;
    if (!first_) time_ += seconds;

    // How fast it has to go to be there in time, for the nearest and for the farthest of what comes.
    Ahead ahead(way, car, around, slowing);
    const auto need_in = [&](float t, const core::Affine &pose, float room) {
        const core::Vec3 eye[] = {shot_.eye_at(time_ + t)};
        return ahead.look(t, pose, room, true, eye).front();
    };
    const core::Vec3 eye = turn_.point(shot_.eye_at(time_));
    const Need now = need_in(0, turn_, kRoom);
    float in = 0, up = 0, reach_to = now.reach, lift_to = now.lift;
    for (float t = ahead.between_looks; t <= kSight; t += ahead.between_looks) {
        const Need need = need_in(t, ahead.pose(t), kRoom + 0.1f);
        const float left = std::max(t - kEarly, 0.05f);
        in = std::max(in, (reach_ - need.reach) / left), up = std::max(up, (need.lift - lift_) / left);
        reach_to = std::min(reach_to, need.reach + kIn * left), lift_to = std::max(lift_to, need.lift - kUp * left);
    }
    if (first_) {
        reach_ = now.reach, lift_ = now.lift;
        first_ = false;
    } else if (seconds > 0) {
        const float takes_on = 1 - std::exp(-seconds * kHurries * 2);
        const float reach_wanted = in >= kIn ? -in : reach_to < reach_ ? -std::min(kIn, (reach_ - reach_to) / 0.2f) : std::min(kOut, (reach_to - reach_) / 0.4f);
        const float lift_wanted = up >= kUp ? up : lift_to > lift_ ? std::min(kUp, (lift_to - lift_) / 0.2f) : -std::min(kDown, (lift_ - lift_to) / 0.4f);
        reach_speed_ += (reach_wanted - reach_speed_) * takes_on, lift_speed_ += (lift_wanted - lift_speed_) * takes_on;
        reach_ = std::clamp(reach_ + reach_speed_ * seconds, 0.0f, 1.0f), lift_ = std::max(lift_ + lift_speed_ * seconds, 0.0f);
        if (reach_ > now.reach) reach_ = now.reach, reach_speed_ = std::min(reach_speed_, 0.0f);
        if (lift_ < now.lift) lift_ = now.lift, lift_speed_ = std::max(lift_speed_, 0.0f);
    }
    View view;
    view.eye = {core::lerp(turn_.origin.x, eye.x, reach_), core::lerp(turn_.origin.y, eye.y, reach_), eye.z + lift_};
    view.look = turn_.point(shot_.look_at(time_));
    return view;
}

} // namespace app
