#include "render/joined.h"

#include <algorithm>

#include "render/screen_pass.h"

namespace render {
namespace {

constexpr std::uint32_t kPoints = 16;                   // of a pixel, one after another
constexpr std::uint32_t kNumbers = 64;                  // of the pictures, for the noise in them: enough that none is seen to come again
constexpr float kNew = 0.1f;                            // how much of what is shown is the picture drawn last, once there are enough of them
constexpr double kLongest = 0.25;                       // seconds between two pictures that go on from one another

// The n-th of points that fill 0..1 evenly wherever one stops.
float halton(std::uint32_t n, std::uint32_t base)
{
    float at = 0, part = 1;
    for (; n > 0; n /= base) part /= static_cast<float>(base), at += part * static_cast<float>(n % base);
    return at;
}

Vec3 across(const Mat4 &m) { return {m.x.x, m.y.x, m.z.x}; }            // the rows of a clip matrix
Vec3 down(const Mat4 &m) { return {m.x.y, m.y.y, m.z.y}; }
Vec3 ahead(const Mat4 &m) { return {m.x.w, m.y.w, m.z.w}; }

} // namespace

ViewMath JoinedPictures::begin(const PictureContext &c, const ViewPlan &plan, const ViewMath &still, Extent size)
{
    before_ = still_;
    moment_before_ = moment_;
    still_ = still;
    moment_ = c.step.previous_seconds + (c.step.seconds - c.step.previous_seconds) * static_cast<double>(c.fraction);
    const double since = moment_ - moment_before_;
    const Image *const last = pictures_[last_].get();
    if (plan.view.cut || since < 0 || since >= kLongest || !last || last->info().width != size.width || last->info().height != size.height) count_ = 0;
    Vec2 off;                                           // pixels. The first one is seen as it is: nothing smooths it
    if (count_ > 0) {
        const std::uint32_t point = (count_ - 1) % kPoints + 1;
        off = {halton(point, 2) - 0.5f, halton(point, 3) - 0.5f};
    }
    drawn_ = shifted(still, {off.x * 2 / static_cast<float>(size.width), off.y * 2 / static_cast<float>(size.height)});
    if (count_ > 0) drawn_.looks = {off.x, off.y, static_cast<float>(count_ % kNumbers + 1)};
    return drawn_;
}

// All that moves by itself, drawn once more into `ways_`: only what the finished picture shows of it counts.
void JoinedPictures::find_ways(const PictureContext &c, const ViewPlan &plan, const ViewMath &cockpit, float cockpit_depth, Image &depth)
{
    const float w = static_cast<float>(ways_->info().width), h = static_cast<float>(ways_->info().height);
    c.commands.use(*ways_, Use::color_target, true);
    const ColorTarget target{.image = ways_.get(), .clear = true};
    c.commands.begin_pass({.colors = {&target, 1}, .extent = ways_->extent()});
    const double step_seconds = c.step.seconds - c.step.previous_seconds, in_scene = c.step.scene_seconds - c.step.previous_scene_seconds;
    const float fraction_before = step_seconds > 0 ? c.fraction - static_cast<float>((moment_ - moment_before_) / step_seconds) : c.fraction;
    const Vec2 off{(drawn_.shift.x - still_.shift.x) * 0.5f * w, (drawn_.shift.y - still_.shift.y) * 0.5f * h};
    const Vec3 eye = still_.camera.position, eye_before = before_.camera.position;
    const Vec3 rows[] = {across(before_.to_clip), down(before_.to_clip), ahead(before_.to_clip)};
    bool bound = false, in_cockpit = false;
    std::uint32_t vertices = 0, indices = 0;
    for (const MovedMesh &m : plan.moved) {
        const Mover &mover = plan.movers[m.mover];
        const core::Affine now = place_of(mover, c.fraction, c.seconds, in_scene, eye), then = place_of(mover, fraction_before, seconds_before_, in_scene, eye_before);
        if (m.scenery && now == then) continue;
        const Buffer *const from = m.vertex_chunk == kSkinnedVertices ? c.skinned : c.step.shelf->chunks[m.vertex_chunk].vertices.get();
        if (!from || m.index_count == 0) continue;
        if (!bound) {
            c.commands.bind(Pipe::moved);
            bind_screen(c, {Bound::sampled(0, depth, Filter::nearest)});
        }
        if (m.cockpit != in_cockpit) {
            in_cockpit = m.cockpit;
            c.commands.view(0, 0, w, h, in_cockpit ? cockpit_depth : 0, 1);
        }
        if (!bound || vertices != m.vertex_chunk || indices != m.index_chunk) {
            c.commands.vertices({from, 0});
            c.commands.indices({c.step.shelf->chunks[m.index_chunk].indices.get(), 0}, true);
            vertices = m.vertex_chunk, indices = m.index_chunk;
            bound = true;
        }
        struct {                                        // moved.vert, moved.frag
            Mat4 to_clip;
            Vec4 was[3], look;
        } push;
        const Mat4 &clip = m.cockpit ? cockpit.to_clip : drawn_.to_clip;
        push.to_clip = {clip * core::vec4(now.x, 0), clip * core::vec4(now.y, 0), clip * core::vec4(now.z, 0), clip * core::vec4(now.origin - eye, 1)};
        for (std::size_t i = 0; i < 3; ++i) push.was[i] = {core::dot(rows[i], then.x), core::dot(rows[i], then.y), core::dot(rows[i], then.z), core::dot(rows[i], then.origin - eye_before)};
        push.look = {off.x, off.y, m.cockpit ? cockpit_depth : 0, 0};
        c.commands.constants(push);
        c.commands.draw_indexed(m.index_count, m.first_index, m.first_vertex);
    }
    c.commands.end_pass();
    c.commands.use(*ways_, Use::sampled);
    c.frame.mark("ways");
}

Image *JoinedPictures::join(const PictureContext &c, const ViewPlan &plan, const ViewMath &cockpit, float cockpit_depth, Image &color, Image &depth)
{
    const Extent size = color.extent();
    constexpr std::uint32_t kDrawn = ImageUse::drawn_into | ImageUse::sampled;
    const std::size_t next = 1 - last_;
    if (!ensure(c, pictures_[last_], {.format = c.formats.smoke, .width = size.width, .height = size.height, .use = kDrawn}) ||
        !ensure(c, pictures_[next], {.format = c.formats.smoke, .width = size.width, .height = size.height, .use = kDrawn}) ||
        !ensure(c, ways_, {.format = c.formats.shade, .width = size.width, .height = size.height, .use = kDrawn})) {
        forget();
        return nullptr;
    }
    if (count_ == 0) before_ = still_, moment_before_ = moment_, seconds_before_ = c.seconds;
    find_ways(c, plan, cockpit, cockpit_depth, depth);
    const Vec3 from = still_.camera.position - before_.camera.position;
    const struct {                                      // joined.frag
        Vec4 was[3], look;
    } push{{row_along(drawn_, size, across(before_.to_clip), from), row_along(drawn_, size, down(before_.to_clip), from), row_along(drawn_, size, ahead(before_.to_clip), from)},
           {(drawn_.shift.x - still_.shift.x) * 0.5f * static_cast<float>(size.width), (drawn_.shift.y - still_.shift.y) * 0.5f * static_cast<float>(size.height),
            std::max(kNew, 1 / static_cast<float>(count_ + 1)), plan.view.draws_sky ? 1.0f : 0.0f}};
    screen_pass(c, Pipe::joined, *pictures_[next], false,
                {Bound::sampled(0, color, Filter::nearest), Bound::sampled(1, depth, Filter::nearest), Bound::sampled(2, *ways_, Filter::nearest),
                 Bound::sampled(3, count_ > 0 ? *pictures_[last_] : *c.black, Filter::linear)}, push);
    last_ = next;
    ++count_;
    seconds_before_ = c.seconds;
    return pictures_[next].get();
}

} // namespace render
