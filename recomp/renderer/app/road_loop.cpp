#include "app/road_loop.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>

namespace app {
namespace {

constexpr float kSpacing = 4;                           // metres between two points of the finished way
constexpr float kStride = 3;                            // of the one who looks for it
constexpr float kReach = 18;                            // how far to each side he looks
constexpr float kLook = 0.5f;                           // metres between two looks
constexpr float kSidewaysAStride = 0.75f;               // the most he turns: about 14 degrees a stride
constexpr float kLongest = 30000;                       // metres
constexpr float kLongestGap = 45;                       // without a road underneath
constexpr float kSight = 48;                            // how far ahead he looks for where the road turns
constexpr float kNarrowest = 2.5f;                      // narrower asphalt is a kerb or a seam

core::Vec2 flat(core::Vec3 v) { return {v.x, v.y}; }
core::Vec3 along(float heading) { return {std::cos(heading), std::sin(heading), 0}; }
core::Vec3 leftwards(float heading) { return {-std::sin(heading), std::cos(heading), 0}; }
float turn_between(float from, float to) { return std::remainder(to - from, 2 * core::kPi); }

struct Band {                                           // of road across the way, metres to the left
    float low, high;
};

using Kinds = std::bitset<256>;                         // of ground, by the game's numbers

// Asphalt, a flooded stretch of it, stone, planks, cobbles, rough asphalt, asphalt under leaves, a metal grate, potholes: what the main roads
// of the tracks are made of. Dirt roads are short cuts, the rest are shoulders and fields.
Kinds paved()
{
    Kinds k;
    for (std::size_t kind : {1u, 4u, 14u, 18u, 19u, 21u, 27u, 30u, 31u}) k.set(kind);
    return k;
}

// The road's bands from side to side of a place, out to `reach`.
std::vector<Band> look_across(const GroundMap &ground, const Kinds &is_road, core::Vec3 middle, float heading, float reach)
{
    std::vector<Band> bands;
    const core::Vec3 left = leftwards(heading);
    float z_right = middle.z, z_left = middle.z;
    // From the middle outwards on both sides, so that the height is followed: a road below the bridge is not this one.
    constexpr int kMostLooks = static_cast<int>(kReach / kLook);
    const int looks = std::min(kMostLooks, static_cast<int>(reach / kLook));
    std::bitset<2 * kMostLooks + 1> road;
    for (int i = 0; i <= looks; ++i)
        for (int sign : {1, -1}) {
            float &z = sign > 0 ? z_left : z_right;
            core::Vec3 p = middle + left * (static_cast<float>(i * sign) * kLook);
            p.z = z;
            const auto hit = ground.under(p, 1.2f, 2);
            if (!hit) continue;
            z = hit->point.z;
            if (is_road[hit->terrain]) road.set(static_cast<std::size_t>(looks + i * sign));
        }
    for (int i = 0, from = -1; i <= 2 * looks + 1; ++i) {
        const bool on = i <= 2 * looks && road[static_cast<std::size_t>(i)];
        if (on && from < 0) from = i;
        if (on || from < 0) continue;
        // a painted line or a drain of another kind does not cut the road in two
        const bool goes_on = i + 2 <= 2 * looks && (road[static_cast<std::size_t>(i + 1)] || road[static_cast<std::size_t>(i + 2)]);
        if (goes_on) continue;
        const Band band{static_cast<float>(from - looks) * kLook, static_cast<float>(i - 1 - looks) * kLook};
        if (band.high - band.low >= kNarrowest) bands.push_back(band);
        from = -1;
    }
    return bands;
}

const Band &nearest(const std::vector<Band> &bands)
{
    auto away = [](const Band &b) { return b.low > 0 ? b.low : b.high < 0 ? -b.high : 0.0f; };
    return *std::min_element(bands.begin(), bands.end(), [&](const Band &x, const Band &y) { return away(x) < away(y); });
}

// Follows the road by its kind of ground.
class Walker {
public:
    Walker(const GroundMap &ground, core::Vec3 at, float heading, const Kinds &road) : ground_(ground), at_(at), heading_(heading), road_(road) {}

    core::Vec3 at() const { return at_; }
    float heading() const { return heading_; }
    bool is_road(std::uint8_t kind) const { return road_[kind]; }

    // False: the road has ended.
    bool stride()
    {
        core::Vec3 next = at_ + along(heading_) * kStride;
        const std::optional<GroundHit> under = ground_.under(next, 2.5f, 4);
        if (under) next.z = under->point.z;
        const std::vector<Band> bands = look_across(ground_, road_, next, heading_, kReach);
        float side = 0;
        if (!bands.empty()) {
            gap_ = 0;
            const Band &road = nearest(bands);
            side = choose(road);
            // Where the road turns he looks for where to, but never leaves the asphalt for it.
            if (sight(next, heading_) < kSight * 0.6f) side = std::clamp(kStride * std::tan(way_out(next)), road.low + 1, road.high - 1);
        } else {
            gap_ += kStride;
            if (gap_ > kLongestGap || !under) return false;
        }
        side = std::clamp(side, -kSidewaysAStride, kSidewaysAStride);
        const core::Vec3 to = next + leftwards(heading_) * side;
        // Half of the turn now, half later: the road's edge has corners that the road has not.
        heading_ += turn_between(heading_, std::atan2(to.y - at_.y, to.x - at_.x)) * 0.5f;
        at_ = to;
        if (const auto hit = ground_.under(at_, 2.5f, 4)) at_.z = hit->point.z;
        return true;
    }

private:
    // How far to the left the way goes on: the middle of the road, or straight ahead where the road is wide or parts.
    float choose(const Band &b)
    {
        const float half = (b.high - b.low) / 2;
        if (half < half_width_ * 1.4f) half_width_ += (std::clamp(half, 2.0f, 8.0f) - half_width_) * 0.1f;
        const float keep = std::min(half, half_width_);
        return std::clamp(0.0f, b.low + keep, b.high - keep);
    }

    // How far the road goes that way in a straight line, metres.
    float sight(core::Vec3 from, float heading) const
    {
        constexpr float kEach = 2, kSeam = 6;
        float seen = 0;
        for (float d = kEach; d <= kSight; d += kEach) {
            core::Vec3 p = from + along(heading) * d;
            const auto hit = ground_.under(p, 1.2f, 2);
            if (hit) from.z += (hit->point.z - from.z);
            if (hit && road_[hit->terrain]) seen = d;
            else if (d - seen > kSeam) break;
        }
        return seen;
    }

    // The turn, to the left, towards where the road goes on farthest; a small one rather than a large one.
    float way_out(core::Vec3 from) const
    {
        float best = 0, best_score = -1e9f;
        for (int i = -14; i <= 14; ++i) {
            const float turn = static_cast<float>(i) * 5 * core::kDegree;
            const float score = sight(from, heading_ + turn) - 9 * std::abs(turn);
            if (score > best_score) best = turn, best_score = score;
        }
        return best;
    }

    const GroundMap &ground_;                           // outlives him
    core::Vec3 at_;
    float heading_;
    Kinds road_;
    float half_width_ = 5;
    float gap_ = 0;
};

// Corners out of the way, the ends of an open one stay.
template <class T>
void smooth(std::vector<T> &p, bool closed, int passes)
{
    const std::size_t n = p.size();
    for (int pass = 0; pass < passes; ++pass) {
        const std::vector<T> old = p;
        for (std::size_t i = closed ? 0 : 1; i < (closed ? n : n - 1); ++i) p[i] = old[i] * 0.5f + (old[(i + n - 1) % n] + old[(i + 1) % n]) * 0.25f;
    }
}

// The way without its corners, and off the road's edges: whoever walks towards where the road goes on, and whoever cuts corners, comes to the
// inner edge of every sharp bend, where the rock is.
std::vector<core::Vec3> finished(const GroundMap &ground, const Kinds &road, std::vector<core::Vec3> p, bool closed)
{
    constexpr float kRoom = 4, kLooksOut = 9;           // metres to the road's edge, where it is that wide
    constexpr int kRounds = 8;
    smooth(p, closed, 24);
    const std::size_t n = p.size();
    for (int round = 0; round < kRounds; ++round) {
        float most = 0;
        std::vector<float> aside(n, 0);
        std::vector<core::Vec3> left(n);
        for (std::size_t i = 0; i < n; ++i) {
            const core::Vec3 on = p[closed ? (i + 1) % n : std::min(i + 1, n - 1)] - p[closed ? (i + n - 1) % n : i - std::min<std::size_t>(i, 1)];
            const float heading = std::atan2(on.y, on.x);
            left[i] = leftwards(heading);
            const std::vector<Band> bands = look_across(ground, road, p[i], heading, kLooksOut);
            if (bands.empty()) continue;                // a gap: as those beside it
            const Band &b = nearest(bands);
            const float keep = std::min((b.high - b.low) / 2, kRoom);
            aside[i] = std::clamp(0.0f, b.low + keep, b.high - keep);
            most = std::max(most, std::abs(aside[i]));
        }
        if (most < kLook) break;
        smooth(aside, closed, 4);
        for (std::size_t i = 0; i < n; ++i) {
            p[i] += left[i] * aside[i];
            if (const auto hit = ground.under(p[i], 2.5f, 4)) p[i].z = hit->point.z;
        }
        smooth(p, closed, 2);
    }
    return p;
}

} // namespace

RoadLoop::RoadLoop(std::vector<core::Vec3> given, bool closed) : closed_(closed)
{
    if (given.size() < 2) return;
    if (closed) given.push_back(given.front());
    std::vector<float> until(given.size(), 0);
    for (std::size_t i = 1; i < given.size(); ++i) until[i] = until[i - 1] + core::length(given[i] - given[i - 1]);
    length_ = until.back();
    if (length_ < kSpacing) return;
    const std::size_t pieces = static_cast<std::size_t>(length_ / kSpacing + 0.5f);
    spacing_ = length_ / static_cast<float>(pieces);
    for (std::size_t i = 0, from = 0; i < pieces + (closed ? 0 : 1); ++i) {
        const float d = std::min(static_cast<float>(i) * spacing_, length_);
        while (from + 2 < given.size() && until[from + 1] < d) ++from;
        const float step = until[from + 1] - until[from];
        points_.push_back(core::lerp(given[from], given[from + 1], step > 0 ? std::clamp((d - until[from]) / step, 0.0f, 1.0f) : 0.0f));
    }
}

RoadLoop::Place RoadLoop::at(float distance) const
{
    if (empty()) return {};
    const auto n = static_cast<std::ptrdiff_t>(points_.size());
    const float beyond = closed_ ? 0 : distance - std::clamp(distance, 0.0f, length_);
    distance = closed_ ? distance - std::floor(distance / length_) * length_ : std::clamp(distance, 0.0f, length_);
    const float in_pieces = distance / spacing_;
    const std::ptrdiff_t i = std::min(static_cast<std::ptrdiff_t>(in_pieces), closed_ ? n - 1 : n - 2);
    const float t = in_pieces - static_cast<float>(i);
    auto point = [&](std::ptrdiff_t k) {
        if (closed_) return points_[static_cast<std::size_t>((k % n + n) % n)];
        if (k < 0) return points_.front() * 2 - points_[1];                             // an open way begins and ends straight
        if (k >= n) return points_.back() * 2 - points_[points_.size() - 2];
        return points_[static_cast<std::size_t>(k)];
    };
    // A curve through the points whose direction and bend do not jump (a cubic B-spline; it cuts corners by centimetres).
    const core::Vec3 a = point(i - 1), b = point(i), c = point(i + 1), d = point(i + 2);
    const float u = 1 - t;
    const core::Vec3 position = (a * (u * u * u) + b * (3 * t * t * t - 6 * t * t + 4) + c * (3 * u * u * u - 6 * u * u + 4) + d * (t * t * t)) * (1.0f / 6);
    const core::Vec3 speed = (a * (-u * u) + b * (3 * t * t - 4 * t) + c * (1 + 2 * t - 3 * t * t) + d * (t * t)) * 0.5f;
    const core::Vec3 bend = a * u + b * (3 * t - 2) + c * (1 - 3 * t) + d * t;
    const float s = std::sqrt(speed.x * speed.x + speed.y * speed.y), heading = std::atan2(speed.y, speed.x);
    if (beyond != 0) return {position + along(heading) * beyond, heading, 0};
    return {position, heading, s > 0 ? (speed.x * bend.y - speed.y * bend.x) / (s * s * s) : 0};
}

RoadLoop::Spot RoadLoop::nearest(core::Vec3 position) const
{
    if (empty()) return {};
    std::size_t best = 0;
    for (std::size_t i = 1; i < points_.size(); ++i)
        if (core::length(points_[i] - position) < core::length(points_[best] - position)) best = i;
    const float there = static_cast<float>(best) * spacing_;
    const bool at_end = !closed_ && (best == 0 || best + 1 == points_.size());
    float at = there + core::dot(position - this->at(there).position, along(this->at(there).heading));
    if (!at_end) at = std::clamp(at, there - spacing_, there + spacing_);
    const Place place = this->at(at);
    return {closed_ ? at - std::floor(at / length_) * length_ : at, core::dot(position - place.position, leftwards(place.heading))};
}

float RoadLoop::between(float from, float to) const { return closed_ ? std::remainder(to - from, length_) : to - from; }

namespace {

struct Way {
    std::vector<core::Vec3> points;
    std::vector<float> headings;
};

// Where on the way he has been here before, if he has: a road can be wide, so also in another lane, if there is road all the way across.
std::optional<std::size_t> met_before(const GroundMap &ground, const Way &way, const Walker &walker)
{
    constexpr std::size_t kNotYet = static_cast<std::size_t>(300 / kStride);            // points just behind are no meeting
    std::optional<std::size_t> best;
    float nearest = 16;
    for (std::size_t i = 0; i + kNotYet < way.points.size(); ++i) {
        const core::Vec3 apart = way.points[i] - walker.at();
        const float away = core::length(flat(apart));
        if (away < nearest && std::abs(apart.z) < 3 && std::abs(turn_between(way.headings[i], walker.heading())) < 0.6f) best = i, nearest = away;
    }
    if (!best || nearest < 4) return best;
    if (static_cast<float>(*best) * kStride > 40) return std::nullopt;                   // beside the start only: elsewhere wait for a nearer place
    const core::Vec3 apart = way.points[*best] - walker.at();
    for (float t = 0.1f; t < 1; t += 0.1f) {
        const auto hit = ground.under(walker.at() + apart * t, 1.5f, 3);
        if (!hit || !walker.is_road(hit->terrain)) return std::nullopt;
    }
    return best;
}

// Closes the way at the point met, over into its lane within some tens of metres.
RoadLoop closed_way(const GroundMap &ground, const Kinds &road, Way way, core::Vec3 last, std::size_t met)
{
    constexpr std::size_t kOver = static_cast<std::size_t>(45 / kStride);
    const std::size_t into = std::min(met + kOver, way.points.size() - 1);
    const core::Vec3 to = way.points[into];
    std::vector<core::Vec3> points(way.points.begin() + static_cast<std::ptrdiff_t>(into), way.points.end());
    for (std::size_t i = 0; i < kOver; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kOver);
        // along the old way, beside it by less and less
        const std::size_t k = std::min(met + i, into);
        const core::Vec3 beside = last - way.points[met];
        points.push_back(way.points[k] + beside * (1 - t * t * (3 - 2 * t)));
    }
    if (core::length(points.back() - to) < 0.1f) points.pop_back();
    return RoadLoop(finished(ground, road, std::move(points), true), true);
}

// A dead end: is there another road off the way he came, the nearest one, that goes on for a while and is not that way back?
std::optional<Walker> other_way(const GroundMap &ground, const Kinds &road, Way &way)
{
    constexpr int kMustGoOn = 120;                      // strides
    constexpr std::size_t kEach = 10, kFarthestBack = 340;
    for (std::size_t back = kEach; back <= kFarthestBack && back < way.points.size(); back += kEach) {
        const std::size_t from = way.points.size() - 1 - back;
        for (float turn : {25.0f, -25.0f, 50.0f, -50.0f, 80.0f, -80.0f}) {
            const Walker begin(ground, way.points[from], way.headings[from] + turn * core::kDegree, road);
            Walker trial = begin;
            int strides = 0;
            while (strides < kMustGoOn && trial.stride()) ++strides;
            const bool known = std::any_of(way.points.begin(), way.points.end(), [&](core::Vec3 p) { return core::length(p - trial.at()) < 20; });
            if (strides < kMustGoOn || known) continue;
            way.points.resize(from + 1);
            way.headings.resize(from + 1);
            return begin;
        }
    }
    return std::nullopt;
}

} // namespace

RoadLoop find_road(const GroundMap &ground, const core::Affine &start)
{
    const std::optional<GroundHit> under = ground.under(start.origin, 3, 6);
    if (!under) return {};
    const Kinds road = paved()[under->terrain] ? paved() : Kinds().set(under->terrain);         // a track may begin on dirt
    std::optional<Walker> walker(std::in_place, ground, under->point, std::atan2(start.x.y, start.x.x), road);
    Way way{{walker->at()}, {walker->heading()}};
    int dead_ends = 0;
    for (int strides = 0; static_cast<float>(strides) * kStride < kLongest; ++strides) {
        if (!walker->stride()) {
            if (++dead_ends > 8) break;
            std::optional<Walker> other = other_way(ground, road, way);
            if (!other) break;
            walker.emplace(*other);
            continue;
        }
        if (const auto met = met_before(ground, way, *walker)) return closed_way(ground, road, std::move(way), walker->at(), *met);
        way.points.push_back(walker->at());
        way.headings.push_back(walker->heading());
    }
    if (static_cast<float>(way.points.size()) * kStride < 100) return {};
    return RoadLoop(finished(ground, road, std::move(way.points), false), false);
}

} // namespace app
