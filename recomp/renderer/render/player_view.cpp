#include "render/player_view.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <string>

#include "core/log.h"
#include "render/diagnostics.h"
#include "render/ground_shades.h"
#include "render/quads.h"
#include "render/screen_pass.h"
#include "render/surface_draws.h"

namespace render {
namespace {

constexpr float kCockpitNear = 0.05f, kCockpitDepth = 0.98f;            // the cockpit's nearest place, and the slice of the depth it lies in
constexpr float kOcclusionReach = 7;                    // metres
// How soft the game makes what is out of focus: the deviation of a bell curve in its pixels, 384 of which across and 448 down are as much
// as its picture is high.
constexpr float kSoft = 1.41f, kPixelsAcross = 384, kPixelsDown = 448;
constexpr float kBloomMadeAt = 1080;                    // the height of the picture the bloom's softness is one texel at
constexpr float kSoftAlready = 3.9f;                    // the deviation of a picture made four times smaller and back, squared, in its pixels

std::uint32_t half(std::uint32_t v) { return std::max((v + 1) / 2, 1u); }

std::uint32_t levels_of(std::uint32_t width, std::uint32_t height, std::uint32_t most)
{
    return std::clamp(static_cast<std::uint32_t>(std::bit_width(std::max(width, height))), 1u, most);
}

struct BlurPush {                       // blur_line.frag
    Vec2 along;
    float deviation = 0;
};
Vec2 texel_of(const Image &i) { return {1 / static_cast<float>(i.info().width), 1 / static_cast<float>(i.info().height)}; }

struct LadderPush {
    std::int32_t from_size[2], to_size[2], level;
};

// Halves or quarters of a depth, level by level (pyramid.comp, ao_ladder.comp).
void step_down(const PictureContext &c, ComputePipe pipe, Image &depth, Image &to)
{
    c.commands.use(depth, Use::depth_read);
    c.commands.use(to, Use::stored, true);
    c.commands.bind(pipe);
    std::uint32_t w = depth.info().width, h = depth.info().height;
    for (std::uint32_t level = 0; level < to.info().levels; ++level) {
        const Bound from = level == 0 ? Bound::sampled(0, depth, Filter::nearest) : Bound::sampled(0, to, Filter::nearest, level - 1, 0);
        c.commands.bind(c.frame.set(SetKind::image, {from, Bound::stored(2, to, level)}));
        const std::uint32_t tw = std::max(to.info().width >> level, 1u), th = std::max(to.info().height >> level, 1u);
        const LadderPush push{{static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)}, {static_cast<std::int32_t>(tw), static_cast<std::int32_t>(th)}, static_cast<std::int32_t>(level)};
        c.commands.constants(push);
        c.commands.dispatch((tw + 7) / 8, (th + 7) / 8);
        c.commands.wait(Wait::compute_to_compute);
        w = tw;
        h = th;
    }
}

} // namespace

void bind_screen(const PictureContext &c, std::initializer_list<Bound> entries)
{
    std::array<Bound, 4> all{};
    for (std::uint32_t i = 0; i < 4; ++i) all[i] = Bound::sampled(i, *c.black, Filter::nearest);
    for (const Bound &b : entries) all[b.binding] = b;
    c.commands.bind(c.frame.set(SetKind::screen, all));
}

Set view_set(const PictureContext &c, const ViewData &view, const Around &around, Image *depth, float past_white)
{
    ViewData own = view;
    own.past_white = {past_white, 1 - 1 / past_white, 1.055f * (std::pow(2 * past_white - 1, 1 / 2.4f) - 1), 0};              // z: past_white.glsl
    own.spread.z = c.step.effects.chrome;
    if (c.settings.filter != TextureFilter::own) own.spread.w = 0;
    const Slice data = c.frame.memory.put_one(own);
    const Shelf &shelf = *c.step.shelf;
    const bool cube = around.picture && around.axes.by != LooksBy::round_picture;
    const Filter reflected = c.settings.filter == TextureFilter::nearest ? Filter::nearest : Filter::linear;
    return c.frame.set(SetKind::view, {Bound::uniform(0, data), Bound::storage(1, c.step.rigs), shelf.surfaces ? Bound::storage(2, *shelf.surfaces) : Bound::storage(2, c.step.surfaces),
                                       Bound::storage(3, c.step.surfaces), Bound::sampled(4, around.picture && !cube ? *around.picture : *c.black, reflected),
                                       Bound::sampled(5, depth ? *depth : *c.black, Filter::nearest),
                                       Bound::sampled(6, cube ? *around.picture : *c.black_cube, reflected),
                                       Bound::sampled(7, c.side_mirrors ? *c.side_mirrors : *c.black, Filter::linear),
                                       Bound::storage(8, c.side_mirror_pairs.buffer ? c.side_mirror_pairs : c.step.rigs)});
}

std::vector<ObjectRecord> place_movers(const PictureContext &c, const ViewPlan &plan, core::Vec3 eye)
{
    std::vector<ObjectRecord> out;
    out.reserve(plan.movers.size() + 1);
    for (const Mover &m : plan.movers) out.push_back(object_record(place_of(m, c.fraction, c.seconds, c.step.scene_seconds - c.step.previous_scene_seconds, eye), m.tint, eye));
    return out;
}

bool ensure(const PictureContext &c, std::shared_ptr<Image> &slot, const ImageInfo &info)
{
    if (!slot || slot->info() != info) {
        auto made = c.memory.image(info);
        if (!made) {
            static std::string told;                    // it may be so for every picture from now on
            if (told != made.error()) core::log_error("{}", told = made.error());
            slot.reset();                               // the one of another kind makes room for the next try
            return false;
        }
        slot = *made;
    }
    c.frame.keep(slot);
    return true;
}

bool PlayerView::make_pictures(const PictureContext &c, Extent size)
{
    size_ = size;
    const std::uint32_t w = size.width, h = size.height;
    constexpr std::uint32_t kDrawn = ImageUse::drawn_into | ImageUse::sampled, kStored = ImageUse::stored | ImageUse::sampled;
    bool fine = ensure(c, color_, {.format = c.formats.scene, .width = w, .height = h, .use = kDrawn});
    fine = fine && ensure(c, depth_, {.format = c.formats.depth, .width = w, .height = h, .use = kDrawn | ImageUse::copied_from});
    if (c.occlusion) {
        const std::uint32_t pw = (w + 3) / 4, ph = (h + 3) / 4;
        fine = fine && ensure(c, pyramid_, {.format = Format::r32f, .width = std::bit_ceil(pw), .height = std::bit_ceil(ph), .levels = levels_of(std::bit_ceil(pw), std::bit_ceil(ph), 8), .use = kStored});
    }
    if (c.settings.ambient_occlusion != Quality::off) {
        const std::uint32_t hw = half(w), hh = half(h);
        fine = fine && ensure(c, ladder_, {.format = Format::r32f, .width = hw, .height = hh, .levels = levels_of(hw, hh, 6), .use = kStored});
        fine = fine && ensure(c, lost_, {.format = c.formats.shade, .width = hw, .height = hh, .use = kDrawn});
        fine = fine && ensure(c, lost_smooth_, {.format = c.formats.shade, .width = hw, .height = hh, .use = kDrawn});
    }
    if (c.settings.antialiasing == Antialiasing::smaa) {
        fine = fine && ensure(c, edges_, {.format = Format::rg8, .width = w, .height = h, .use = kDrawn});
        fine = fine && ensure(c, weights_, {.format = Format::rgba8, .width = w, .height = h, .use = kDrawn});
    }
    return fine;
}

// A mark for each submesh of the scenery that was in the picture: all of them at first.
core::Result<bool> PlayerView::ready_marks(const PictureContext &c)
{
    const std::shared_ptr<const StockScenery> &scenery = c.step.scenery;
    if (seen_ && !seen_scenery_.owner_before(scenery) && !scenery.owner_before(seen_scenery_)) {
        c.frame.keep(seen_);
        return true;
    }
    auto made = c.memory.buffer(std::uint64_t{scenery ? std::max(scenery->mark_count, 1u) : 1u} * 4, BufferUse::storage | BufferUse::copied_to, MemoryKind::card);
    if (!made) return core::Error{made.error()};
    seen_ = *made;
    seen_scenery_ = scenery;
    c.frame.keep(seen_);
    c.commands.fill(*seen_, 0, seen_->size(), 1);
    c.commands.wait(Wait::copy_to_any);
    return true;
}

void PlayerView::pyramid(const PictureContext &c)
{
    // its first level is larger than a quarter of the picture where that is no power of two: every level is then a clean half
    c.commands.use(*depth_, Use::depth_read);
    c.commands.use(*pyramid_, Use::stored, true);
    step_down(c, ComputePipe::pyramid, *depth_, *pyramid_);
}

void PlayerView::occlusion(const PictureContext &c)
{
    step_down(c, ComputePipe::ao_ladder, *depth_, *ladder_);
    c.commands.wait(Wait::compute_to_draw);
    c.frame.mark("occlusion, ladder");
    struct {
        Vec4 line, spread;
        std::int32_t looks[4];
    } push{{math_.depth_line.x, math_.depth_line.y, 2 / static_cast<float>(size_.width), 2 / static_cast<float>(size_.height)},
           {math_.tan_x, math_.tan_y, kOcclusionReach, std::max(72.0f, 0.5f * whole_height())},
           {c.settings.ambient_occlusion == Quality::high ? 16 : c.settings.ambient_occlusion == Quality::medium ? 12 : 8, static_cast<std::int32_t>(ladder_->info().levels),
            static_cast<std::int32_t>(size_.width) - 1, static_cast<std::int32_t>(size_.height) - 1}};
    screen_pass(c, Pipe::ao, *lost_, false,
                {Bound::sampled(0, *depth_, Filter::nearest), Bound::sampled(1, *ladder_, Filter::nearest)}, push);
    c.frame.mark("occlusion");
    const Vec2 texel{1 / static_cast<float>(lost_->info().width), 1 / static_cast<float>(lost_->info().height)};
    screen_pass(c, Pipe::ao_blur, *lost_smooth_, false, {Bound::sampled(0, *lost_, Filter::nearest)}, texel);
}

// sky: over that too.
void PlayerView::air(const PictureContext &c, const ViewPlan &plan, bool shaded, bool sky) const
{
    const ViewData data = view_data(math_, plan.view.fog, size_, c.fraction, c.seconds, {});
    const bool fog = data.fog_curve.w > 0;
    if (!fog && !shaded) return;
    struct {
        Vec4 color, curve, line;
    } push{core::vec4(plan.view.fog.colour, c.settings.occlusion_strength), data.fog_curve, {data.depth_line.x, data.depth_line.y, 0, 0}};
    if (shaded) {
        push.line.z = 1 / static_cast<float>(lost_smooth_->info().width);
        push.line.w = 1 / static_cast<float>(lost_smooth_->info().height);
    }
    const Bound depth = Bound::sampled(0, *depth_, Filter::nearest);
    // the pass lies a hair before the sky: the depth test leaves the sky out
    c.commands.view(0, 0, static_cast<float>(size_.width), static_cast<float>(size_.height), 1e-12f, 1e-12f);
    c.commands.depth(true, false);
    c.commands.stencil(shaded, 0);      // without the shade the world and the cars are one
    c.commands.bind(shaded ? Pipe::air_shaded : Pipe::air_plain);
    if (shaded) bind_screen(c, {depth, Bound::sampled(1, *lost_smooth_, Filter::nearest)});
    else bind_screen(c, {depth});
    c.commands.constants(push);
    c.commands.draw(3);
    if (shaded && fog) {
        c.commands.bind(Pipe::air_plain);
        c.commands.draw(3);
    }
    if (sky && fog) {                   // it is as far as there is fog: 1 / ahead is 0 in its pixels
        push.line = {};
        c.commands.view(0, 0, static_cast<float>(size_.width), static_cast<float>(size_.height), 0, 0);
        c.commands.stencil(false, 0);
        c.commands.bind(Pipe::air_sky);
        c.commands.constants(push);
        c.commands.draw(3);
    }
    c.commands.view(size_);
}

void PlayerView::smooth_edges(const PictureContext &c, bool fits)
{
    const Vec4 rt{1 / static_cast<float>(size_.width), 1 / static_cast<float>(size_.height), static_cast<float>(size_.width), static_cast<float>(size_.height)};
    const struct {                      // smaa.glsl
        Vec4 rt, look;
    } push{rt, c.settings.fine_edges ? Vec4{0.05f, 32, 16, 0} : Vec4{0.1f, 16, 8, 0}};
    screen_pass(c, Pipe::smaa_edges, *edges_, true, {Bound::sampled(0, *color_, Filter::linear)}, push);
    screen_pass(c, Pipe::smaa_weights, *weights_, true,
                {Bound::sampled(0, *edges_, Filter::linear), Bound::sampled(1, *c.smaa.area, Filter::linear), Bound::sampled(2, *c.smaa.search, Filter::linear)}, push);
    if (fits) return;                   // the last step is compose()'s
    if (!ensure(c, smooth_, {.format = c.formats.scene, .width = size_.width, .height = size_.height, .use = ImageUse::drawn_into | ImageUse::sampled})) return;
    const ComposePush plain{.rt = rt, .light = {0, c.past_white, c.past_white > 1 ? 1.0f : 0.0f, 0}};
    screen_pass(c, Pipe::smooth_picture, *smooth_, false, {Bound::sampled(0, *color_, Filter::linear), Bound::sampled(1, *weights_, Filter::linear)}, plain);
    world_ = smooth_.get();
    edges_weighed_ = false;
}

bool PlayerView::make_small_pictures(const PictureContext &c)
{
    constexpr std::uint32_t kDrawn = ImageUse::drawn_into | ImageUse::sampled;
    const std::uint32_t hw = half(size_.width), hh = half(size_.height), qw = half(hw), qh = half(hh);
    return ensure(c, glow_half_, {.format = c.formats.glow, .width = hw, .height = hh, .use = kDrawn}) && ensure(c, glow_across_, {.format = c.formats.glow, .width = qw, .height = qh, .use = kDrawn}) &&
           ensure(c, glow_, {.format = c.formats.glow, .width = qw, .height = qh, .use = kDrawn});
}

// What is out of focus: the picture made soft, over itself. It comes before all that looks at the picture as a whole: the edges to be
// smoothed and the bright places are the ones that are seen.
void PlayerView::focus(const PictureContext &c)
{
    const world::Camera &camera = math_.camera;
    const bool lens = c.settings.depth_of_field && camera.focus_fade > 0, all = c.step.effects.blur_world;
    if ((!lens && !all) || !make_small_pictures(c)) return;
    const float height = whole_height();
    auto deviation = [&](float pixels, float texel) {   // what is left to do, in texels
        const float wanted = kSoft / pixels * height, more = std::sqrt(std::max(wanted * wanted - kSoftAlready, 0.0f)) / texel;
        return more < 0.25f ? 0.0f : more;
    };
    screen_pass(c, Pipe::blur_line, *glow_half_, false, {Bound::sampled(0, *color_, Filter::linear)}, BlurPush{});
    screen_pass(c, Pipe::blur_line, *glow_across_, false, {Bound::sampled(0, *glow_half_, Filter::linear)}, BlurPush{{texel_of(*glow_half_).x, 0}, deviation(kPixelsAcross, 2)});
    screen_pass(c, Pipe::blur_line, *glow_, false, {Bound::sampled(0, *glow_across_, Filter::linear)}, BlurPush{{0, texel_of(*glow_across_).y}, deviation(kPixelsDown, 4)});
    const struct {                      // focus.frag
        Vec4 lens, line;
    } push{{camera.focus_near, camera.focus_far, lens ? 1 / camera.focus_fade : 0, all ? 1.0f : 0.0f}, {math_.depth_line.x, math_.depth_line.y, 0, 0}};
    c.commands.use(*color_, Use::color_target);
    const ColorTarget target{.image = color_.get()};
    c.commands.begin_pass({.colors = {&target, 1}, .extent = size_});
    c.commands.bind(Pipe::focus);
    bind_screen(c, {Bound::sampled(0, *glow_, Filter::linear), Bound::sampled(1, *depth_, Filter::nearest)});
    c.commands.constants(push);
    c.commands.draw(3);
    c.commands.end_pass();
    c.commands.use(*color_, Use::sampled);
    c.frame.mark("focus");
}

void PlayerView::bloom(const PictureContext &c)
{
    if (c.settings.bloom <= 0 || !make_small_pictures(c)) return;
    const float wide = whole_height() / kBloomMadeAt;         // texels: as much of the picture whatever its size
    screen_pass(c, Pipe::bloom_bright, *glow_half_, false, {Bound::sampled(0, *world_, Filter::linear)}, texel_of(*world_));
    screen_pass(c, Pipe::blur_line, *glow_across_, false, {Bound::sampled(0, *glow_half_, Filter::linear)}, BlurPush{{texel_of(*glow_half_).x, 0}, wide});
    screen_pass(c, Pipe::blur_line, *glow_, false, {Bound::sampled(0, *glow_across_, Filter::linear)}, BlurPush{{0, texel_of(*glow_across_).y}, wide});
    c.frame.mark("bloom");
}

core::Result<bool> PlayerView::draw(PictureContext &c, const ViewPlan &plan, const ViewMath &still, Extent size, bool fits, const Around &around, std::size_t number,
                                   const Rect &place)
{
    const bool joins = c.settings.antialiasing == Antialiasing::taa;
    if (!joins) joined_.forget();
    math_ = joins ? joined_.begin(c, plan, still, size) : still;
    const ViewMath &math = math_, in_cockpit = with_near(math, kCockpitNear);
    if (!make_pictures(c, size)) return core::Error{"no memory for the picture"};
    const bool shaded = c.settings.ambient_occlusion != Quality::off, twice = c.cull_on_card && c.occlusion && plan.world_count > 0;
    const std::vector<ObjectRecord> movers = place_movers(c, plan, math.camera.position);
    const std::uint32_t levels = twice ? pyramid_->info().levels : 0, all = static_cast<std::uint32_t>(plan.candidates.size());
    CullJob job{.step = &c.step, .plan = &plan, .view = cull_view(math, size, levels), .movers = movers, .count = all, .mode = CullMode::frame, .place = 32 + number * 2};

    CulledDraws before, rest;
    if (twice) {
        if (const auto ready = ready_marks(c); !ready) return ready;
        job.seen = seen_.get();
        job.mode = CullMode::seen_before;
        job.count = plan.world_count;
        auto done = c.culling.on_the_card(c.frame, c.commands, {&job, 1}, c.slides, *c.black);
        if (!done) return core::Error{done.error()};
        before = std::move(done->front());
    } else {
        auto done = c.cull_on_card ? c.culling.on_the_card(c.frame, c.commands, {&job, 1}, c.slides, *c.black) : c.culling.on_the_processor(c.frame, c.commands, {&job, 1}, c.slides, c.told);
        if (!done) return core::Error{done.error()};
        rest = std::move(done->front());
    }
    c.frame.mark("cull");

    const Vec2 shown = place.high - place.low;
    const SmokeGrid smoke = smoke_grid(diagnostics().small_smoke ? c.settings.particles : Quality::off, size, {static_cast<std::uint32_t>(shown.x), static_cast<std::uint32_t>(shown.y)});
    ViewData seen = view_data(math, plan.view.fog, size, c.fraction, c.seconds, around.axes);
    seen.smoke = {smoke.part.x, smoke.part.y, 0, 0};
    const Set seen_from = view_set(c, seen, around, depth_.get(), c.past_white);
    Set cockpit_from;
    if (plan.has_cockpit) cockpit_from = view_set(c, view_data(in_cockpit, plan.view.fog, size, c.fraction, c.seconds, around.axes), around, depth_.get(), c.past_white);
    SurfaceDraws draws(c.step, c.skinned, c.commands);
    const float w = static_cast<float>(size.width), h = static_cast<float>(size.height);

    c.commands.use(*color_, Use::color_target, true);
    c.commands.use(*depth_, Use::depth_target, true);
    ColorTarget target{.image = color_.get(), .clear = true};
    PassInfo pass{.colors = {&target, 1}, .depth = depth_.get(), .clear_depth = true, .extent = size};
    auto draw_again = [&] {             // go on where the pass before left off
        c.commands.use(*color_, Use::color_target);
        c.commands.use(*depth_, Use::depth_target);
        target.clear = false;
        pass.clear_depth = false;
        c.commands.begin_pass(pass);
        draws.look_from(seen_from);
    };
    c.commands.begin_pass(pass);
    draws.look_from(seen_from);
    if (twice) {
        draws.draw(plan, Part::world, before);
        c.commands.end_pass();
        c.frame.mark("world");
        pyramid(c);
        job.pyramid = pyramid_.get();
        job.mode = CullMode::the_rest;
        job.count = all;
        job.place += 1;
        auto done = c.culling.on_the_card(c.frame, c.commands, {&job, 1}, c.slides, *c.black);
        if (!done) return core::Error{done.error()};
        rest = std::move(done->front());
        c.frame.mark("cull");
        draw_again();
    }
    draws.draw(plan, Part::world, rest);
    draws.draw(plan, Part::moving, rest);
    // What lies on the ground, and what shows through a wet road, the sky too, is in the fog that lies before the ground: the air's, not
    // one of its own. A mark on the road shows no sky.
    const auto in_no_fog = [&] { draws.look_from(view_set(c, view_data(math, {}, size, c.fraction, c.seconds, around.axes), around, nullptr, c.past_white)); };
    const bool sky_in_air = std::any_of(plan.see_through_world.begin(), plan.see_through_world.end(), [](const Run &r) { return r.kind == Run::Kind::bucket; });
    if (sky_in_air) in_no_fog();
    draws.draw(plan, Part::sky, rest);
    if (!sky_in_air && !plan.see_through_world.empty()) in_no_fog();
    draws.draw(plan, plan.see_through_world, rest, false);
    draw_quads(c, c.step.back_quads, Pipe::quad_behind, place, size);
    c.commands.view(size);
    draws.look_from(seen_from);
    if (shaded || c.world_depth_to) {
        c.commands.end_pass();
        c.frame.mark("world");
        if (c.world_depth_to) {
            c.commands.use(*depth_, Use::copied_from);
            c.commands.copy(*depth_, *c.world_depth_to);
        }
        if (shaded) occlusion(c);
        c.frame.mark("occlusion, smoothed");
        draw_again();
    }
    draws.draw(plan, Part::cars, rest);
    draws.solid_effects(plan);
    if (plan.has_cockpit) {
        c.commands.view(0, 0, w, h, kCockpitDepth, 1);
        draws.look_from(cockpit_from);
        draws.draw(plan, Part::cockpit, rest);
        c.commands.view(size);
    }
    c.commands.end_pass();
    c.frame.mark("cars");

    c.commands.use(*depth_, Use::depth_read);
    small_smoke_.draw(c, plan, math, size, smoke, draws, seen, around, *depth_);
    c.commands.use(*color_, Use::color_target);
    target.clear = false;
    pass.clear_depth = false;
    pass.writes_depth = false;
    c.commands.begin_pass(pass);
    draws.look_from(seen_from, false);
    lay_ground_shades(c.frame, c.commands, c.step, c.fraction, math, size, only_in(plan.view.kind));
    c.shadows.lay(c.frame, c.commands, math, *depth_, 1, only_in(plan.view.kind));
    c.frame.mark("shadows");
    air(c, plan, shaded, sky_in_air);
    c.frame.mark("air");
    draws.look_from(seen_from, false);
    see_through(c, plan, rest, draws, seen_from, pass);
    if (plan.view.draws_effects && !c.step.sun.empty()) {
        const float share = math.camera.share;
        std::vector<SunRecord> sun = c.step.sun;
        for (SunRecord &s : sun) {
            const Vec3 at = core::xyz(s.place) - math.camera.position;
            s.place = core::vec4(at, s.place.w);
            s.size = s.size * (1 / share);              // two players see it as large as one does
            s.offset.x /= share, s.offset.y /= share;
        }
        draws.sun(c.frame.memory.put(std::span<const SunRecord>(sun)), c.step.sun_rows);
    }
    if (plan.has_cockpit) {
        c.commands.view(0, 0, w, h, kCockpitDepth, 1);
        draws.look_from(cockpit_from, false);
        draws.draw(plan, plan.cockpit_see_through, rest, false);
        c.commands.view(size);
    }
    draw_quads(c, c.step.round_quads, Pipe::quad_round, place, size);
    c.commands.end_pass();
    c.frame.mark("see-through");
    trail(c, plan);

    c.commands.use(*color_, Use::sampled);
    focus(c);
    shown_ = place.high - place.low;
    edges_weighed_ = c.settings.antialiasing == Antialiasing::smaa;
    world_ = color_.get();
    if (edges_weighed_) smooth_edges(c, fits);
    if (joins)
        if (Image *const whole = joined_.join(c, plan, in_cockpit, kCockpitDepth, *color_, *depth_)) world_ = whole;
    c.frame.mark("edges");
    bloom(c);
    ++pictures_;
    photographed_ = c.step.effects.photo.on() && plan.view.kind == ViewKind::main && ensure(c, finished_, color_->info());
    if (photographed_) {
        c.commands.use(*finished_, Use::color_target, true);
        const ColorTarget whole{.image = finished_.get(), .forget = true};
        c.commands.begin_pass({.colors = {&whole, 1}, .extent = size_});
        finish(c, plan, {Pipe::composed, Pipe::composed_smooth, Pipe::composed_sharp}, false);
        c.commands.end_pass();
        c.commands.use(*finished_, Use::sampled);
    } else {
        finished_.reset();
    }
    return true;
}

// In their order; a cloud that was drawn small is laid over where it comes. Water hides what comes after it: it writes the depth that all
// the rest only reads, so it has passes of its own.
void PlayerView::see_through(const PictureContext &c, const ViewPlan &plan, const CulledDraws &culled, SurfaceDraws &draws, const Set &seen_from, PassInfo pass) const
{
    const std::span<const Run> runs = plan.see_through;
    const bool soft = c.settings.particles >= Quality::medium;
    auto hides = [&](std::size_t i) { return runs[i].kind == Run::Kind::bucket && plan.buckets[runs[i].first].writes_depth; };
    auto pass_that_writes = [&](bool writes) {
        c.commands.end_pass();
        c.commands.use(*color_, Use::color_target);
        c.commands.use(*depth_, writes ? Use::depth_target : Use::depth_read);
        pass.writes_depth = writes;
        c.commands.begin_pass(pass);
        draws.look_from(seen_from, writes);
    };
    std::size_t cloud = 0;
    for (std::size_t i = 0; i < runs.size();) {
        if (cloud < small_smoke_.count() && small_smoke_.run(cloud) == i) {
            small_smoke_.lay(c, cloud, math_, *depth_);
            draws.look_from(seen_from, false);
            ++cloud, ++i;
            continue;
        }
        const std::size_t end = cloud < small_smoke_.count() ? small_smoke_.run(cloud) : runs.size(), first = i;
        const bool writes = hides(i);
        while (i < end && hides(i) == writes) ++i;
        if (writes) pass_that_writes(true);
        draws.draw(plan, runs.subspan(first, i - first), culled, soft);
        if (writes) pass_that_writes(false);
    }
}

void PlayerView::trail(const PictureContext &c, const ViewPlan &plan)
{
    constexpr double kGamesPictures = 30;               // a second, in a race: each keeps so much of the one before
    const Trail &t = plan.view.trail;
    const double now = c.now;
    if (!t.on()) {
        trail_.reset();
        trail_seconds_ = -1;
        return;
    }
    const Image *const before = trail_.get();
    if (!ensure(c, trail_, {.format = c.formats.smoke, .width = size_.width, .height = size_.height, .use = ImageUse::drawn_into | ImageUse::sampled})) return;
    if (trail_.get() != before) trail_seconds_ = -1;    // a new one holds nothing yet
    const double since = now - trail_seconds_;
    const bool goes_on = trail_seconds_ >= 0 && since >= 0 && since < 0.25 && !plan.view.cut;
    const struct {
        Vec4 kept;
    } push{{t.edge, t.middle, goes_on ? static_cast<float>(since * kGamesPictures) : 1.0f, goes_on ? 1.0f : 0.0f}};
    c.commands.use(*color_, Use::sampled);
    c.commands.use(*trail_, Use::color_target, !goes_on);
    const ColorTarget target{.image = trail_.get(), .clear = !goes_on};
    c.commands.begin_pass({.colors = {&target, 1}, .extent = size_});
    c.commands.bind(Pipe::trail);
    const std::shared_ptr<Image> mask = c.textures.image_of(plan.trail_mask);
    bind_screen(c, {Bound::sampled(0, *color_, Filter::nearest), Bound::sampled(1, mask ? *mask : *c.black, Filter::linear)});
    c.commands.constants(push);
    c.commands.draw(3);
    c.commands.end_pass();
    c.commands.use(*trail_, Use::sampled);
    if (goes_on) screen_pass(c, Pipe::trail_shown, *color_, false, {Bound::sampled(0, *trail_, Filter::nearest)}, push);
    trail_seconds_ = now;
    c.frame.mark("trail");
}

void PlayerView::compose(const PictureContext &c, const ViewPlan &plan, const PixelRect &place) const
{
    const float x = static_cast<float>(place.x), y = static_cast<float>(place.y);
    const float w = static_cast<float>(place.size.width), h = static_cast<float>(place.size.height);
    c.commands.view(x, y, w, h);
    c.commands.clip(place.x, place.y, place.size.width, place.size.height);
    if (!photographed_) {
        finish(c, plan, {Pipe::compose, Pipe::compose_smooth, Pipe::compose_sharp}, true);
        return;
    }
    const Photo &photo = c.step.effects.photo;
    const struct {                      // photo.frag
        Vec4 size, photo;
        std::int32_t look;
        float past_white;
    } push{{w, h, x, y},
           {static_cast<float>(photo.effect), static_cast<float>(pictures_ % 4096), static_cast<float>(photo.date), static_cast<float>(photo.minutes)}, photo.look, c.past_white};
    c.commands.bind(Pipe::photo);
    bind_screen(c, {Bound::sampled(0, *finished_, Filter::linear)});
    c.commands.constants(push);
    c.commands.draw(3);
}

// The finished world with its glow and the scene's grey and tint.
void PlayerView::finish(const PictureContext &c, const ViewPlan &plan, const LastStep &step, bool to_window) const
{
    const View &v = plan.view;
    const float grey = std::clamp(core::lerp(v.previous_grey, v.grey, c.fraction), 0.0f, 1.0f);
    ComposePush push{.rt = {1 / static_cast<float>(size_.width), 1 / static_cast<float>(size_.height), static_cast<float>(size_.width), static_cast<float>(size_.height)},
                     .tint = core::vec4(c.step.effects.tint, grey),
                     .light = {glow_ ? c.settings.bloom : 0, c.past_white, !to_window && c.past_white > 1 ? 1.0f : 0.0f, 0}};
    // Sharper by the window's pixels where the world has more of them, or a finely drawn one would hardly be sharper. Joined pictures alone are soft.
    const bool sharp = c.settings.antialiasing == Antialiasing::taa && c.settings.sharpness > 0;
    if (sharp) push.rt = {std::max(push.rt.x, 1 / std::max(shown_.x, 1.0f)), std::max(push.rt.y, 1 / std::max(shown_.y, 1.0f)), std::min(c.settings.sharpness, 1.0f), 0};
    c.commands.bind(edges_weighed_ ? step.smooth : sharp ? step.sharp : step.plain);
    bind_screen(c, {Bound::sampled(0, *world_, Filter::linear), Bound::sampled(1, edges_weighed_ ? *weights_ : *c.black, Filter::linear),
                    Bound::sampled(2, push.light.x > 0 ? *glow_ : *c.black, Filter::linear)});
    c.commands.constants(push);
    c.commands.draw(3);
}

} // namespace render
