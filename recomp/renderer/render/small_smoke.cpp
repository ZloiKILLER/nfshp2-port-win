#include "render/small_smoke.h"

#include <algorithm>
#include <cmath>

#include "render/player_view.h"

namespace render {
namespace {

constexpr std::uint32_t kQuarter = 4;   // Quality::medium: pixels of the picture to a texel each way
constexpr std::uint32_t kMost = 4;      // clouds of a view with a picture of their own
constexpr float kNear = 0.05f;          // metres
constexpr float kMargin = 2;            // texels: the laying over looks at those round a pixel

struct OverPush {                       // smoke_over.frag
    Vec4 look;
    std::int32_t last[4];
    Vec4 part;
};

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

void SmallSmoke::draw(const PictureContext &c, const ViewPlan &plan, const ViewMath &math, Extent size, const SmokeGrid &grid, SurfaceDraws &draws, const Set &seen_from)
{
    clouds_.clear();
    grid_ = grid;
    drawn_ = {.views = static_cast<double>(size.width) * size.height};
    // Made before the first cloud needs it: a large one takes its time. No memory for it: all at the picture's own size then.
    const ImageInfo info{.format = c.formats.smoke, .width = grid.size.width, .height = grid.size.height, .layers = kMost, .use = ImageUse::drawn_into | ImageUse::sampled};
    if (grid.part.x <= 1 || !ensure(c, picture_, info)) picture_.reset();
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

    c.commands.use(*picture_, Use::color_target, true);
    for (std::size_t i = 0; i < clouds_.size(); ++i) {
        const Run &r = plan.see_through[clouds_[i].run];
        const ColorTarget target{.image = picture_.get(), .layer = static_cast<std::uint32_t>(i), .clear = true};
        c.commands.begin_pass({.colors = {&target, 1}, .extent = picture_->extent()});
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
    const CloudSize &s = clouds_[cloud].size;
    const std::uint32_t width = depth.info().width, height = depth.info().height;
    const Vec2 margin = grid_.part * kMargin;
    const auto left = static_cast<std::uint32_t>(std::max(s.left - margin.x, 0.0f)), top = static_cast<std::uint32_t>(std::max(s.top - margin.y, 0.0f));
    const auto right = std::min(static_cast<std::uint32_t>(s.right + margin.x), width), bottom = std::min(static_cast<std::uint32_t>(s.bottom + margin.y), height);
    c.commands.bind(Pipe::smoke_over);
    c.commands.depth(false, false);
    c.commands.stencil(false, 0);
    // the layout has four pictures; what the shader does not read shows black
    c.commands.bind(c.frame.set(SetKind::screen, {Bound::sampled(0, *picture_, Filter::linear, 0, static_cast<std::uint32_t>(cloud)), Bound::sampled(1, depth, Filter::nearest),
                                                  Bound::sampled(2, *c.black, Filter::nearest), Bound::sampled(3, *c.black, Filter::nearest)}));
    const OverPush push{{1 / static_cast<float>(picture_->info().width), 1 / static_cast<float>(picture_->info().height), math.depth_line.x, math.depth_line.y},
                        {static_cast<std::int32_t>(picture_->info().width) - 1, static_cast<std::int32_t>(picture_->info().height) - 1, static_cast<std::int32_t>(width) - 1,
                         static_cast<std::int32_t>(height) - 1},
                        {grid_.part.x, grid_.part.y, 0, 0}};
    c.commands.constants(push);
    c.commands.clip(static_cast<std::int32_t>(left), static_cast<std::int32_t>(top), right - left, bottom - top);
    c.commands.draw(3);
    c.commands.clip(0, 0, width, height);
}

} // namespace render
