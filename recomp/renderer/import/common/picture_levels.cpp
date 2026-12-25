#include "import/common/picture_levels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <span>
#include <vector>

namespace disc {
namespace {

using Pixels = std::span<std::uint8_t>;

Pixels level_of(world::Texture &t, int level) { return Pixels(t.rgba).subspan(t.level_offset(level), t.level_bytes(level)); }

// How far from what is seen a hidden texel still gets a colour: farther than any smoothing reaches (16 looks in a row, 8 to each side).
constexpr int kFilled = 16;

// The hidden texels in rings round the seen ones: each the mean of its neighbours that have a colour already.
class Filling {
public:
    Filling(Pixels pixels, int width, int height, bool repeats_u, bool repeats_v)
        : p_(pixels.data()), width_(width), height_(height), repeats_u_(repeats_u), repeats_v_(repeats_v), state_(static_cast<std::size_t>(width) * static_cast<std::size_t>(height)),
          on_edge_(state_.size()), beside_{-width - 1, -width, -width + 1, -1, 1, width - 1, width, width + 1}
    {
    }

    void run()
    {
        const int count = width_ * height_;
        int hidden = 0;
        for (int i = 0; i < count; ++i) hidden += state_[at(i)] = p_[at(i) * 4 + 3] != 0 ? kHasColour : kHidden;
        if (hidden == 0 || hidden == count) return;                     // none of one kind or of the other
        for (int x = 0; x < width_; ++x) on_edge_[at(x)] = on_edge_[at(count - 1 - x)] = 1;
        for (int y = 0; y < height_; ++y) on_edge_[at(y * width_)] = on_edge_[at(y * width_ + width_ - 1)] = 1;
        std::vector<int> ring, next;
        for (int i = 0; i < count; ++i)
            if (state_[at(i)] == kHidden && touches_colour(i)) ring.push_back(i);
        for (const int i : ring) state_[at(i)] = kWaits;
        for (int rings = 0; !ring.empty() && rings < kFilled; ++rings) {
            for (const int i : ring) take_mean(i);
            for (const int i : ring) state_[at(i)] = kHasColour;
            next.clear();
            for (const int i : ring)
                each_neighbour(i, [&](int n) {
                    if (state_[at(n)] != kHidden) return;
                    state_[at(n)] = kWaits;
                    next.push_back(n);
                });
            ring.swap(next);
        }
    }

private:
    enum State : std::uint8_t { kHasColour, kHidden, kWaits };
    static std::size_t at(int i) { return static_cast<std::size_t>(i); }

    template <class F>
    void each_neighbour(int i, F &&f) const
    {
        if (!on_edge_[at(i)]) {
            for (const int d : beside_) f(i + d);
            return;
        }
        const int x = i % width_, y = i / width_;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                int nx = x + dx, ny = y + dy;
                if (repeats_u_) nx = (nx + width_) % width_;
                if (repeats_v_) ny = (ny + height_) % height_;
                if (nx >= 0 && nx < width_ && ny >= 0 && ny < height_ && (dx != 0 || dy != 0)) f(ny * width_ + nx);
            }
    }

    bool touches_colour(int i) const
    {
        unsigned found = 0;
        each_neighbour(i, [&](int n) { found |= state_[at(n)] == kHasColour; });
        return found != 0;
    }

    void take_mean(int i)
    {
        std::uint64_t sum = 0;                          // three sums of 16 bits
        unsigned of = 0;
        each_neighbour(i, [&](int n) {
            const std::uint64_t counts = state_[at(n)] == kHasColour;
            const std::uint8_t *c = p_ + at(n) * 4;
            sum += (c[0] | std::uint64_t{c[1]} << 16 | std::uint64_t{c[2]} << 32) * counts;
            of += static_cast<unsigned>(counts);
        });
        static constexpr unsigned kOneOver[9] = {0, 65536, 32768, 21846, 16384, 13108, 10923, 9363, 8192};         // exact for sums of eight bytes
        std::uint8_t *to = p_ + at(i) * 4;
        for (int c = 0; c < 3; ++c) to[c] = static_cast<std::uint8_t>((static_cast<unsigned>(sum >> (c * 16) & 0xffff) + of / 2) * kOneOver[of] >> 16);
    }

    std::uint8_t *p_;
    int width_, height_;
    bool repeats_u_, repeats_v_;
    std::vector<std::uint8_t> state_, on_edge_;
    std::array<int, 8> beside_;
};

void halve(std::span<const std::uint8_t> from, std::size_t from_width, std::size_t from_height, Pixels to, std::size_t width, std::size_t height, bool weigh)
{
    for (std::size_t y = 0, at = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x, at += 4) {
            unsigned sum[4] = {}, weighed[3] = {};
            for (std::size_t k = 0; k < 4; ++k) {
                const std::size_t sx = std::min(x * 2 + k % 2, from_width - 1), sy = std::min(y * 2 + k / 2, from_height - 1), p = (sy * from_width + sx) * 4;
                for (std::size_t c = 0; c < 3; ++c) {
                    sum[c] += from[p + c];
                    weighed[c] += unsigned{from[p + c]} * from[p + 3];
                }
                sum[3] += from[p + 3];
            }
            for (std::size_t c = 0; c < 3; ++c)
                to[at + c] = static_cast<std::uint8_t>(weigh && sum[3] ? (weighed[c] + sum[3] / 2) / sum[3] : (sum[c] + 2) / 4);
            to[at + 3] = static_cast<std::uint8_t>((sum[3] + 2) / 4);
        }
}

// How much of a level is there on the screen: the card smooths its alpha first and cuts it then. A straw a texel wide is under the cut with
// half of the way to its neighbour, so the texels that stay say too much of a picture of straws.
class Seen {
public:
    Seen(std::span<const std::uint8_t> pixels, int width, int height, const world::Texture &how, double cut)
        : alphas_(static_cast<std::size_t>(width) * static_cast<std::size_t>(height)), width_(width), height_(height), smooth_(how.smooth),
          repeats_u_(how.wrap_u == world::Wrap::repeat), repeats_v_(how.wrap_v == world::Wrap::repeat), cut_(static_cast<int>(std::ceil(cut * 255 * kWhole)))
    {
        for (std::size_t i = 0; i < alphas_.size(); ++i) alphas_[i] = pixels[i * 4 + 3];
        while (width_ / step_ * (height_ / step_) > kPlaces) step_ += 2;                       // odd: in step with no fence
    }

    double share(double times) const
    {
        std::array<int, 256> raised{};
        for (std::size_t a = 0; a < raised.size(); ++a) raised[a] = raised_alpha(static_cast<std::uint8_t>(a), times);
        const auto at = [&](int x, int y) { return raised[alphas_[static_cast<std::size_t>(y * width_ + x)]]; };
        int stay = 0, all = 0;
        for (int y = 0; y < height_; y += step_)
            for (int x = 0; x < width_; x += step_) {
                if (!smooth_) {
                    ++all, stay += at(x, y) * kWhole >= cut_;
                    continue;
                }
                const int right = next(x, width_, repeats_u_), below = next(y, height_, repeats_v_);
                const int a = at(x, y), b = at(right, y), c = at(x, below), d = at(right, below);
                all += kLooks * kLooks;
                if (std::max({a, b, c, d}) * kWhole < cut_) continue;
                for (int v = 1; v < kParts; v += 2)     // looks at the middles of 4 x 4 fields between the four texels
                    for (int u = 1; u < kParts; u += 2)
                        stay += (a * (kParts - u) + b * u) * (kParts - v) + (c * (kParts - u) + d * u) * v >= cut_;
            }
        return static_cast<double>(stay) / all;
    }

    static std::uint8_t raised_alpha(std::uint8_t a, double times) { return static_cast<std::uint8_t>(std::min(a * times + 0.5, 255.0)); }

private:
    static constexpr int kLooks = 4, kParts = kLooks * 2, kWhole = kParts * kParts, kPlaces = 1 << 14;
    static int next(int i, int of, bool repeats) { return i + 1 < of ? i + 1 : repeats ? 0 : i; }

    std::vector<std::uint8_t> alphas_;
    int width_, height_, step_ = 1;
    bool smooth_, repeats_u_, repeats_v_;
    int cut_;
};

Seen seen(world::Texture &t, int level, double cut) { return {level_of(t, level), t.level_width(level), t.level_height(level), t, cut}; }

void keep_share(world::Texture &t, int level, double cut, double share)
{
    const Seen now = seen(t, level, cut);
    double low = 0.25, high = 8;
    for (int i = 0; i < 12; ++i) {
        const double middle = (low + high) / 2;
        (now.share(middle) > share ? high : low) = middle;
    }
    // on a level of a few texels the share goes in leaps: to the side of the leap that is fewer times off, never to nothing at all
    const double times = now.share(high) * now.share(low) <= share * share ? high : low;
    const Pixels p = level_of(t, level);
    for (std::size_t i = 3; i < p.size(); i += 4) p[i] = Seen::raised_alpha(p[i], times);
}

} // namespace

AlphaUse use_of_alpha(bool gloss, bool blended, float least, float cut)
{
    if (gloss) return AlphaUse::none;
    if (blended) return AlphaUse::see_through;
    return least < cut ? AlphaUse::holes : AlphaUse::none;
}

void fill_hidden_colours(world::Texture &t)
{
    for (int level = 0; level < t.levels; ++level)
        Filling(level_of(t, level), t.level_width(level), t.level_height(level), t.wrap_u == world::Wrap::repeat, t.wrap_v == world::Wrap::repeat).run();
}

void complete_levels(world::Texture &t, AlphaUse use, float cut)
{
    const int first = t.levels;
    while ((t.width >> t.levels) > 0 || (t.height >> t.levels) > 0) ++t.levels;
    if (t.levels == first) return;
    t.rgba.resize(t.level_offset(t.levels));
    const double share = use == AlphaUse::holes ? seen(t, 0, cut).share(1) : 0;
    // The levels are made of each other before their alpha is raised: raised alphas would weigh the next one wrongly.
    for (int level = first; level < t.levels; ++level)
        halve(level_of(t, level - 1), static_cast<std::size_t>(t.level_width(level - 1)), static_cast<std::size_t>(t.level_height(level - 1)), level_of(t, level),
              static_cast<std::size_t>(t.level_width(level)), static_cast<std::size_t>(t.level_height(level)), use != AlphaUse::none);
    if (use == AlphaUse::holes)
        for (int level = first; level < t.levels; ++level) keep_share(t, level, cut, share);
}

world::Texture mixed(const world::Texture &from, const world::Texture &to, int part, int of)
{
    world::Texture t = from;
    t.name = std::format("{}+{}/{}", from.name, part, of);
    t.hash = {};
    t.content_id = 0;
    const std::size_t bytes = std::min(from.rgba.size(), to.rgba.size());
    for (std::size_t i = 0; i < bytes; ++i) t.rgba[i] = static_cast<std::uint8_t>((from.rgba[i] * (of - part) + to.rgba[i] * part + of / 2) / of);
    return t;
}

} // namespace disc
