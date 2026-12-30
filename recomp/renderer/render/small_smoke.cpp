#include "render/small_smoke.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "render/player_view.h"
#include "render/screen_pass.h"

namespace render {
namespace {

constexpr std::uint32_t kQuarter = 4;   // Quality::medium: pixels of the picture to a texel each way
constexpr std::uint32_t kMost = 4;      // clouds of a view with a picture of their own
constexpr float kNear = 0.05f;          // metres
constexpr float kMargin = 2;            // texels: the laying over looks at those round a pixel
constexpr std::int32_t kAside = 2;      // texels: the card finds the four round a place by numbers of its own, and one past them is not to be one never drawn
constexpr std::int32_t kTile = 32;      // texels: a card that draws in tiles takes whole ones

struct DepthPush {                      // smoke_depth.frag
    Vec2 part;
    std::int32_t last[2];
};
struct OverPush {                       // smoke_over.frag
    Vec4 look;
    std::int32_t last[4];
    Vec4 part;
};

PixelRect both(const PixelRect &a, const PixelRect &b)
{
    const std::int32_t x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    const auto right = std::max(a.x + static_cast<std::int32_t>(a.size.width), b.x + static_cast<std::int32_t>(b.size.width));
    const auto bottom = std::max(a.y + static_cast<std::int32_t>(a.size.height), b.y + static_cast<std::int32_t>(b.size.height));
    return {x, y, {static_cast<std::uint32_t>(right - x), static_cast<std::uint32_t>(bottom - y)}};
}

} // namespace

CloudSize size_of_cloud(std::span<const ParticleRecord> puffs, const ViewMath &math, float t, Extent picture)
{
    const float w = static_cast<float>(picture.width), h = static_cast<float>(picture.height);
    CloudSize cloud{w, h, 0, 0, 0};
    for (const ParticleRecord &p : puffs) {
        const Vec3 at = core::lerp(p.before, p.now, t) - math.camera.position;
        const Vec2 half{core::lerp(p.size.x, p.size.z, t) / 2, core::lerp(p.size.y, p.size.w, t) / 2};
        const float radius = core::length(half), ahead = core::dot(at, math.axes.ahead);
        const bool leans = core::dot(p.along, p.along) > 0;             // along its way: a part of it is nearer than its middle
        if (ahead + (leans ? radius : 0) <= kNear) continue;
        float left = 0, top = 0, right = w, bottom = h, whole = w * h;
        if (ahead > kNear) {
            const Vec4 clip = math.to_clip * core::vec4(at, 1);
            const float nearest = std::max(leans ? ahead - radius : ahead, kNear);
            const float a_metre_x = w / (2 * std::abs(math.tan_x) * nearest), a_metre_y = h / (2 * math.tan_y * nearest);
            const float x = (clip.x / clip.w + 1) / 2 * w, y = (clip.y / clip.w + 1) / 2 * h, rx = radius * a_metre_x, ry = radius * a_metre_y;
            left = std::max(x - rx, 0.0f), right = std::min(x + rx, w), top = std::max(y - ry, 0.0f), bottom = std::min(y + ry, h);
            if (left >= right || top >= bottom) continue;
            const float shown = (right - left) * (bottom - top) / (4 * rx * ry);
            whole = 4 * half.x * half.y * a_metre_x * a_metre_y * shown;
        }
        cloud.left = std::min(cloud.left, left), cloud.right = std::max(cloud.right, right);
        cloud.top = std::min(cloud.top, top), cloud.bottom = std::max(cloud.bottom, bottom);
        cloud.drawn += static_cast<double>(whole);
    }
    if (cloud.left >= cloud.right || cloud.top >= cloud.bottom) return {};
    return cloud;
}

// At a quarter it is worth it from half a million pixels on that cover the cloud's place once. What a larger picture saves is less by the
// pixels it still has.
bool worth_its_own_picture(const CloudSize &cloud, float part)
{
    const auto saved = [](double p) { return 1 - 1 / (p * p); };
    const double pixels = cloud.drawn * saved(static_cast<double>(part)) / saved(kQuarter);
    return pixels >= 500000 && pixels >= cloud.around();
}

SmokeGrid smoke_grid(Quality particles, Extent picture, Extent shown)
{
    if (particles == Quality::medium) return {{(picture.width + kQuarter - 1) / kQuarter, (picture.height + kQuarter - 1) / kQuarter}, {kQuarter, kQuarter}};
    if (particles != Quality::high || shown.width == 0 || shown.height == 0 || picture.width <= shown.width || picture.height <= shown.height) return {picture};
    return {shown, {static_cast<float>(picture.width) / static_cast<float>(shown.width), static_cast<float>(picture.height) / static_cast<float>(shown.height)}};
}

PixelRect laid_over(const CloudSize &s, const SmokeGrid &grid, Extent picture)
{
    const Vec2 margin = grid.part * kMargin;
    const auto left = static_cast<std::uint32_t>(std::max(s.left - margin.x, 0.0f)), top = static_cast<std::uint32_t>(std::max(s.top - margin.y, 0.0f));
    const auto right = std::min(static_cast<std::uint32_t>(s.right + margin.x), picture.width), bottom = std::min(static_cast<std::uint32_t>(s.bottom + margin.y), picture.height);
    return {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top), {right - left, bottom - top}};
}

PixelRect texels_for(const PixelRect &laid, const SmokeGrid &grid)
{
    // the first and the last texel for `count` pixels from `at` on: smoke_over.frag takes two by two of them, from floor((pixel + 0.5) / part - 0.5) on
    const auto row = [](std::int32_t at, std::uint32_t count, float part, std::uint32_t all, std::int32_t &first, std::uint32_t &texels) {
        const auto corner = [&](std::int32_t pixel) { return static_cast<std::int32_t>(std::floor((static_cast<float>(pixel) + 0.5f) / part - 0.5f)); };
        const std::int32_t low = std::max(corner(at) - kAside, 0), high = corner(at + static_cast<std::int32_t>(count) - 1) + 1 + kAside;
        first = low / kTile * kTile;
        texels = static_cast<std::uint32_t>(std::min((high / kTile + 1) * kTile, static_cast<std::int32_t>(all)) - first);
    };
    PixelRect out;
    row(laid.x, laid.size.width, grid.part.x, grid.size.width, out.x, out.size.width);
    row(laid.y, laid.size.height, grid.part.y, grid.size.height, out.y, out.size.height);
    return out;
}

void SmallSmoke::draw(const PictureContext &c, const ViewPlan &plan, const ViewMath &math, Extent size, const SmokeGrid &grid, SurfaceDraws &draws, const ViewData &seen,
                      const Around &around, Image &depth)
{
    clouds_.clear();
    grid_ = grid;
    drawn_ = {.views = static_cast<double>(size.width) * size.height};
    // Made before the first cloud needs it: a large one takes its time. No memory for it: all at the picture's own size then.
    const ImageInfo info{.format = c.formats.smoke, .width = grid.size.width, .height = grid.size.height, .layers = kMost, .use = ImageUse::drawn_into | ImageUse::sampled};
    const ImageInfo of_depth{.format = format_of(Target::distance, c.formats), .width = grid.size.width, .height = grid.size.height, .use = ImageUse::drawn_into | ImageUse::sampled};
    if (grid.part.x <= 1 || !ensure(c, picture_, info) || !ensure(c, depth_, of_depth)) picture_.reset(), depth_.reset();
    for (std::size_t i = 0; i < plan.see_through.size(); ++i) {
        const Run &r = plan.see_through[i];
        if (r.kind != Run::Kind::particles || !r.tests_depth || !r.soft) continue;
        const CloudSize cloud = size_of_cloud(std::span(plan.particle_records).subspan(r.first, r.count), math, c.fraction, size);
        drawn_.all += cloud.drawn;
        if (picture_ && worth_its_own_picture(cloud, grid.part.x)) clouds_.push_back({i, cloud});
    }
    if (clouds_.size() > kMost) {
        std::sort(clouds_.begin(), clouds_.end(), [](const Cloud &a, const Cloud &b) { return a.size.drawn > b.size.drawn; });
        clouds_.resize(kMost);
        std::sort(clouds_.begin(), clouds_.end(), [](const Cloud &a, const Cloud &b) { return a.run < b.run; });
    }
    if (clouds_.empty()) return;

    std::array<PixelRect, kMost> areas;
    PixelRect all;
    for (std::size_t i = 0; i < clouds_.size(); ++i) {
        areas[i] = texels_for(laid_over(clouds_[i].size, grid, depth.extent()), grid);
        all = i ? both(all, areas[i]) : areas[i];
    }
    c.commands.use(*depth_, Use::color_target, true);
    const ColorTarget copied{.image = depth_.get(), .forget = true};
    c.commands.begin_pass({.colors = {&copied, 1}, .extent = depth_->extent(), .area = all});
    c.commands.bind(Pipe::smoke_depth);
    bind_screen(c, {Bound::sampled(0, depth, Filter::nearest)});
    c.commands.constants(DepthPush{grid.part, {static_cast<std::int32_t>(size.width) - 1, static_cast<std::int32_t>(size.height) - 1}});
    c.commands.draw(3);
    c.commands.end_pass();
    c.commands.use(*depth_, Use::sampled);
    const Set seen_from = view_set(c, seen, around, depth_.get(), c.past_white);

    c.commands.use(*picture_, Use::color_target, true);
    for (std::size_t i = 0; i < clouds_.size(); ++i) {
        const Run &r = plan.see_through[clouds_[i].run];
        const ColorTarget target{.image = picture_.get(), .layer = static_cast<std::uint32_t>(i), .clear = true};
        c.commands.begin_pass({.colors = {&target, 1}, .extent = picture_->extent(), .area = areas[i]});
        c.commands.view(0, 0, static_cast<float>(size.width) / grid.part.x, static_cast<float>(size.height) / grid.part.y);
        draws.look_from(seen_from);
        draws.particles(plan, r, Pipe::particle_small);
        c.commands.end_pass();
        drawn_.smaller += clouds_[i].size.drawn;
    }
    c.commands.use(*picture_, Use::sampled);
    c.frame.mark("smoke");
}

void SmallSmoke::lay(const PictureContext &c, std::size_t cloud, const ViewMath &math, Image &depth) const
{
    const Extent picture = depth.extent(), small = picture_->extent();
    const PixelRect laid = laid_over(clouds_[cloud].size, grid_, picture);
    c.commands.bind(Pipe::smoke_over);
    c.commands.depth(false, false);
    c.commands.stencil(false, 0);
    bind_screen(c, {Bound::sampled(0, *picture_, Filter::linear, 0, static_cast<std::uint32_t>(cloud)), Bound::sampled(1, depth, Filter::nearest)});
    c.commands.constants(OverPush{{1 / static_cast<float>(small.width), 1 / static_cast<float>(small.height), math.depth_line.x, math.depth_line.y},
                                  {static_cast<std::int32_t>(small.width) - 1, static_cast<std::int32_t>(small.height) - 1, static_cast<std::int32_t>(picture.width) - 1,
                                   static_cast<std::int32_t>(picture.height) - 1},
                                  {grid_.part.x, grid_.part.y, 0, 0}});
    c.commands.clip(laid.x, laid.y, laid.size.width, laid.size.height);
    c.commands.draw(3);
    c.commands.clip(0, 0, picture.width, picture.height);
}

} // namespace render
