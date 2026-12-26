#include "app/squares_before.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

using core::Vec2;

constexpr float kOpaque = 1000;                         // an alpha that makes any but nothing whole: it is not gone into step by step
constexpr float kAnother = 0.02f;                       // of a picture: what goes farther along it in a step shows another part of it
constexpr float kSame = 0.002f;                         // of a picture: less than a texel
constexpr std::size_t kRound[4] = {0, 1, 3, 2};         // the corners in the order they go round it

Vec2 shown(const render::QuadCorner &c) { return c.q != 0 ? Vec2{c.uv.x / c.q, c.uv.y / c.q} : c.uv; }
float apart(Vec2 a, Vec2 b) { return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)); }

// The map cuts each of its marks by its edge and gives the corners from the topmost on. As a mark turns, another corner is that; by the
// picture each is known again. 0: it has not turned so.
std::size_t turned(const Square &before, const Square &now)
{
    for (std::size_t by = 1; by < 4; ++by) {
        bool all = true;
        for (std::size_t i = 0; i < 4; ++i) all &= apart(shown(before[kRound[(i + by) % 4]]), shown(now[kRound[i]])) <= kSame;
        if (all) return by;
    }
    return 0;
}

struct Side {                                           // a square along one of its axes: where it begins and ends, and what of the picture
    float from, to, first, last;
};
bool sides(const Square &s, float unit, Side (&out)[2])
{
    const float still = unit * 0.01f;
    const Vec2 p[4] = {shown(s[0]), shown(s[1]), shown(s[2]), shown(s[3])};
    const auto near = [](float a, float b, float by) { return std::abs(a - b) <= by; };
    if (!near(s[0].position.x, s[2].position.x, still) || !near(s[1].position.x, s[3].position.x, still) || !near(p[0].x, p[2].x, 1e-4f) || !near(p[1].x, p[3].x, 1e-4f)) return false;
    if (!near(s[0].position.y, s[1].position.y, still) || !near(s[2].position.y, s[3].position.y, still) || !near(p[0].y, p[1].y, 1e-4f) || !near(p[2].y, p[3].y, 1e-4f)) return false;
    out[0] = {s[0].position.x, s[3].position.x, p[0].x, p[3].x};
    out[1] = {s[0].position.y, s[3].position.y, p[0].y, p[3].y};
    return true;
}

// Whether the two are one picture behind a window's edge, which hides more or less of it: as large as it was, and one of its ends the same.
bool behind_an_edge(const Side &a, const Side &b, float unit)
{
    const float nothing = unit * 0.01f, wide_a = a.to - a.from, wide_b = b.to - b.from;
    const float first = std::abs(a.first - b.first), last = std::abs(a.last - b.last);
    if (first <= kSame && last <= kSame) return true;
    const bool gone_a = std::abs(wide_a) <= nothing, gone_b = std::abs(wide_b) <= nothing;
    if (gone_a && gone_b) return true;
    const float scale_a = gone_a ? 0 : (a.last - a.first) / wide_a, scale_b = gone_b ? 0 : (b.last - b.first) / wide_b;
    if (gone_a || gone_b) {                             // all of it was, or is, behind the edge, no farther than it goes in a step
        const Side &there = gone_a ? b : a;
        const float at = gone_a ? a.first : b.first, scale = gone_a ? scale_b : scale_a;
        const float way = std::abs(scale) * std::max(std::abs(a.from - b.from), std::abs(a.to - b.to)) + kSame;
        return at >= std::min(there.first, there.last) - way && at <= std::max(there.first, there.last) + way;
    }
    return std::min(first, last) <= kSame && std::abs(scale_a - scale_b) <= 0.02f * std::abs(scale_b);
}

bool cut_by_an_edge(const Square &before, const Square &now, float unit)
{
    Side a[2], b[2];
    return sides(before, unit, a) && sides(now, unit, b) && behind_an_edge(a[0], b[0], unit) && behind_an_edge(a[1], b[1], unit);
}

float slid_along(const Square &before, const Square &now)              // how far another part of the picture it shows
{
    float slid = 0;
    for (std::size_t k = 0; k < 4; ++k) slid = std::max(slid, apart(shown(before[k]), shown(now[k])));
    return slid;
}

bool as_large(const Square &a, const Square &b, float unit)
{
    const float same = unit * 0.25f;
    return apart(a[1].position - a[0].position, b[1].position - b[0].position) <= same && apart(a[2].position - a[0].position, b[2].position - b[0].position) <= same;
}

} // namespace

std::vector<int> same_pieces(std::span<const unsigned> numbers_before, std::span<const Square> before, std::span<const unsigned> numbers_now, std::span<const Square> now, float unit)
{
    std::vector<int> out(numbers_now.size(), -1);
    if (std::ranges::equal(numbers_before, numbers_now)) {
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<int>(i);
        return out;
    }
    bool any = false;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto at = std::ranges::find(numbers_before, numbers_now[i]);
        if (at == numbers_before.end()) continue;
        const std::size_t k = static_cast<std::size_t>(at - numbers_before.begin());
        if (slid_along(before[k], now[i]) > kSame && !cut_by_an_edge(before[k], now[i], unit)) return {};
        out[i] = static_cast<int>(k), any = true;
    }
    return any ? out : std::vector<int>{};
}

std::vector<SquareBefore> squares_before(std::span<const Square> before, std::span<const Square> now, float unit)
{
    std::vector<SquareBefore> out(now.size());
    std::vector<std::size_t> others;                    // another letter, wider or narrower: it does not grow out of the last one
    Vec2 way;
    std::size_t went = 0;
    for (std::size_t i = 0; i < now.size(); ++i) {
        Square &from = out[i].corners = before[i];
        const float slid = slid_along(from, now[i]);
        if (slid > kSame && cut_by_an_edge(before[i], now[i], unit)) {
            out[i].cut = true;
        } else if (slid > kAnother) {
            if (const std::size_t by = turned(before[i], now[i])) {
                for (std::size_t k = 0; k < 4; ++k) from[kRound[k]] = before[i][kRound[(k + by) % 4]];
            } else {
                for (std::size_t k = 0; k < 4; ++k) from[k].uv = now[i][k].uv, from[k].q = now[i][k].q;
                if (!as_large(before[i], now[i], unit)) others.push_back(i);
            }
        }
        for (std::size_t k = 0; k < 4; ++k)
            if ((from[k].colour.w >= kOpaque) != (now[i][k].colour.w >= kOpaque)) from[k].colour = now[i][k].colour;
        if (out[i].cut || (!others.empty() && others.back() == i)) continue;
        for (std::size_t k = 0; k < 4; ++k) way = way + (now[i][k].position - from[k].position), ++went;
    }
    if (went) way = way * (1 / static_cast<float>(went));
    for (const std::size_t i : others)                  // each in its own place, and with the rest if they move
        for (std::size_t k = 0; k < 4; ++k) out[i].corners[k].position = now[i][k].position - way;
    return out;
}

} // namespace app
