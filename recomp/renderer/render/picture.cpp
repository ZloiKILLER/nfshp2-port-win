#include "render/picture.h"
#include "render/quads.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "render/screen_pass.h"
#include "render/surface_draws.h"

namespace render {
namespace {

constexpr std::uint32_t kMirrorLevels = 4;

Vec2 slide_of(const world::TextureScroll &s, double seconds)
{
    if (s.step > 0) seconds = std::floor(seconds / static_cast<double>(s.step)) * static_cast<double>(s.step);
    auto part = [&](float speed) {
        const double v = static_cast<double>(speed) * seconds;
        return static_cast<float>(v - std::floor(v));
    };
    return {part(s.speed.x), part(s.speed.y)};
}

} // namespace

PixelRect pixels_of(const Rect &place, Extent window)
{
    auto at = [](float v, std::uint32_t size) { return static_cast<std::int32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * static_cast<float>(size))); };
    const std::int32_t x0 = at(place.low.x, window.width), y0 = at(place.low.y, window.height), x1 = at(place.high.x, window.width), y1 = at(place.high.y, window.height);
    return {x0, y0, {static_cast<std::uint32_t>(std::max(x1 - x0, 1)), static_cast<std::uint32_t>(std::max(y1 - y0, 1))}};
}

Extent picture_size(const Rect &place, Extent window, float scale)
{
    const PixelRect p = pixels_of(place, window);
    if (scale == 1) return p.size;
    auto scaled = [&](std::uint32_t v) { return std::clamp(static_cast<std::uint32_t>(std::lround(static_cast<float>(v) * scale)), 16u, 8192u); };
    return {scaled(p.size.width), scaled(p.size.height)};
}

core::Result<std::shared_ptr<const StockPicture>> PictureMaker::mirror_for(const Frame &frame)
{
    const auto view = std::find_if(frame.views.begin(), frame.views.end(), [](const View &v) { return v.kind == ViewKind::mirror; });
    if (view == frame.views.end()) return std::shared_ptr<const StockPicture>();
    const ImageInfo info{.format = formats_.scene, .width = static_cast<std::uint32_t>(std::clamp(view->picture_width > 0 ? view->picture_width : 512, 16, 4096)),
                         .height = static_cast<std::uint32_t>(std::clamp(view->picture_height > 0 ? view->picture_height : 128, 16, 4096)),
                         .levels = kMirrorLevels,
                         .use = ImageUse::drawn_into | ImageUse::sampled | ImageUse::shown | ImageUse::copied_from | ImageUse::copied_to};
    if (!mirror_ || mirror_->image->info() != info) {
        auto image = memory_.image(info);
        if (!image) return core::Error{image.error()};
        const auto slot = textures_.add(*image, {.repeats_u = false, .repeats_v = false, .of_world = true, .smooth_when_small = true});    // a car's own mirrors show it
        if (!slot) return core::Error{slot.error()};
        mirror_ = std::make_shared<StockPicture>(textures_, *image, *slot);
    }
    return std::shared_ptr<const StockPicture>(mirror_);
}

void PictureMaker::skin(PictureContext &c)
{
    const Step &step = c.step;
    if (step.skinned.empty()) return;
    const std::uint64_t size = std::uint64_t{step.skinned_vertices} * 32;
    if (!skinned_ || skinned_->size() < size) {
        auto made = memory_.buffer(size * 2, BufferUse::vertices | BufferUse::storage, MemoryKind::card);
        if (!made) return;
        skinned_ = *made;
    }
    c.frame.keep(skinned_);
    c.skinned = skinned_.get();
    std::vector<BoneRecord> bones;
    for (const world::BonePose &b : step.bones) {
        const ObjectRecord r = object_record(core::between(b.previous, b.current, c.fraction), {});
        bones.push_back({r.row0, r.row1, r.row2});
    }
    const Slice poses = bones.empty() ? Slice{} : c.frame.memory.put(std::span<const BoneRecord>(bones));
    c.commands.wait(Wait::any_to_compute);
    c.commands.bind(ComputePipe::skin);
    for (const SkinnedMesh &s : step.skinned) {
        if (s.pages) continue;
        const StockMesh &mesh = s.library->meshes[s.mesh];
        c.commands.bind(c.frame.set(SetKind::skin, {Bound::storage(0, *step.shelf->chunks[mesh.chunk].vertices), Bound::storage(1, *step.shelf->weights), Bound::storage(2, poses),
                                                    Bound::storage(3, *skinned_)}));
        const std::uint32_t push[] = {mesh.first_vertex, s.first_vertex, mesh.vertex_count, mesh.first_weight, s.first_bone};
        c.commands.constants(push);
        c.commands.dispatch((mesh.vertex_count + 63) / 64);
    }
    bool bound = false;
    for (const SkinnedMesh &s : step.skinned) {
        if (!s.pages) continue;
        if (!bound) c.commands.bind(ComputePipe::cloth), bound = true;
        const double turn = std::max(c.seconds + static_cast<double>(s.ahead_seconds), 0.0) * static_cast<double>(s.pages->meshes_per_second), whole = std::floor(turn);
        const std::size_t count = s.pages->meshes.size(), page = static_cast<std::size_t>(whole) % count;
        const StockMesh &from = s.library->meshes[s.pages->meshes[page].index], &next = s.library->meshes[s.pages->meshes[(page + 1) % count].index];
        c.commands.bind(c.frame.set(SetKind::skin, {Bound::storage(0, *step.shelf->chunks[from.chunk].vertices), Bound::storage(1, *step.shelf->chunks[next.chunk].vertices),
                                                    Bound::storage(3, *skinned_)}));
        const std::uint32_t push[] = {from.first_vertex, next.first_vertex, s.first_vertex, from.vertex_count, std::bit_cast<std::uint32_t>(static_cast<float>(turn - whole))};
        c.commands.constants(push);
        c.commands.dispatch((from.vertex_count + 63) / 64);
    }
    c.commands.wait(Wait::compute_to_draw);
}

bool PictureMaker::make_black_cube(PictureContext &c)
{
    const Image *const before = black_cube_.get();
    if (!ensure(c, black_cube_, {.format = formats_.scene, .width = 1, .height = 1, .layers = 6, .cube = true, .use = ImageUse::drawn_into | ImageUse::sampled})) return false;
    c.black_cube = black_cube_.get();
    if (c.black_cube == before) return true;
    c.commands.use(*black_cube_, Use::color_target, true);
    for (std::uint32_t face = 0; face < 6; ++face) {
        const ColorTarget target{.image = black_cube_.get(), .layer = face, .clear = true};
        c.commands.begin_pass({.colors = {&target, 1}, .extent = {1, 1}});
        c.commands.end_pass();
    }
    c.commands.use(*black_cube_, Use::sampled);
    return true;
}

// The mirror's picture with those before it, as sharp as the player's, back in its own place: that one is shown.
void PictureMaker::join_mirror(const PictureContext &c, const PlainView &mirror)
{
    Image *const whole = mirror_joined_.join(c, *mirror.plan, mirror.math, 0, *mirror.color, *mirror.depth);
    if (!whole) return;
    const Extent size = mirror.color->extent();
    const ComposePush push{.rt = {1 / static_cast<float>(size.width), 1 / static_cast<float>(size.height), std::min(c.settings.sharpness, 1.0f), 0},
                           .light = {0, c.past_white, c.past_white > 1 ? 1.0f : 0.0f, 0}};
    screen_pass(c, c.settings.sharpness > 0 ? Pipe::composed_sharp : Pipe::composed, *mirror.color, false, {Bound::sampled(0, *whole, Filter::linear)}, push);
    c.frame.mark(mirror.name);
}

core::Result<bool> PictureMaker::draw(const PictureOrder &order, DrawnFrame &frame, Commands &commands, Image &window, Told &told)
{
    const Step &step = *order.step;
    frame.keep(order.step);
    const double now = step.previous_seconds + (step.seconds - step.previous_seconds) * static_cast<double>(order.fraction);
    const double in_scene = step.previous_scene_seconds + (step.scene_seconds - step.previous_scene_seconds) * static_cast<double>(order.fraction);
    const double seconds = step.animation_step > 0 ? std::floor(in_scene / step.animation_step + 1e-6) * step.animation_step : in_scene;
    std::vector<Vec2> slides;
    for (const world::TextureScroll &s : step.scrolls) slides.push_back(slide_of(s, in_scene));             // whatever animation_step says
    const std::shared_ptr<Image> black = textures_.image_of(TextureTable::kBlack);
    PictureContext c{.memory = memory_, .textures = textures_, .culling = culling_, .smaa = smaa_, .formats = formats_, .settings = order.settings, .frame = frame,
                     .commands = commands, .step = step, .shadows = shadows_, .slides = slides, .black = black.get(), .fraction = order.fraction,
                     .seconds = seconds, .now = now, .cull_on_card = order.cull_on_card, .occlusion = order.occlusion,
                     .past_white = order.past_white, .told = told};
    frame.mark("");
    if (!make_black_cube(c)) return core::Error{"no memory for the picture"};
    skin(c);
    if (const auto cast = shadows_.cast(frame, commands, step, order.fraction, seconds, order.settings.shadows, order.settings.shadow_softness); !cast) return cast;
    frame.mark("shadow map");
    if (!step.side_mirrors.empty()) {                   // what they shade is drawn by pipes that ask for these, whatever the setting is by now
        if (order.settings.shadows == Quality::high) {
            if (const auto cast = on_cars_.cast_side_mirrors(frame, commands, step, order.fraction, seconds, order.settings.shadow_softness); !cast) return cast;
        } else {
            on_cars_.clear();
        }
        c.side_mirrors = on_cars_.map();
        c.side_mirror_pairs = frame.memory.put(std::span<const SideMirrorPair>(on_cars_.pair_records(step)));
        if (!c.side_mirror_pairs.buffer) return core::Error{"no memory for the side mirrors' shadows"};
        frame.mark("side mirrors' shadows");
    }

    std::vector<PlainView> small;
    for (std::uint8_t p = 0; p < 2; ++p) surroundings_[p].collect(c, p, small);
    if (const auto done = draw_plain_views(c, small); !done) return done;

    // the players' views, and what the paint in them reflects
    const Extent size = window.extent();
    struct Seen {
        const ViewPlan *plan = nullptr;
        ViewMath math;
        Around around;
        PixelRect place{};
        Extent picture{};
        float fraction = 1;
    };
    // What the paint of a view reflects: by its own paint, and as its own eye sees it.
    const auto around_of = [&](const ViewPlan &v, const ViewMath &m, std::size_t player) -> Around {
        if (!v.has_paint) return {};
        if (step.has_surroundings)                      // not what was round a car in the race before
            return {textures_.image_of(step.surroundings), {LooksBy::round_picture, {-m.axes.right, m.axes.down, m.axes.ahead}, {}}};
        Around around = surroundings_[player].seen_by(c, m.axes);
        if (!around.picture && player == 1) around = surroundings_[0].seen_by(c, m.axes);
        return around;
    };
    std::array<Seen, 2> seen;
    for (const ViewPlan &v : step.views) {
        if (v.view.kind != ViewKind::main && v.view.kind != ViewKind::player_two) continue;
        const std::size_t p = v.view.kind == ViewKind::main ? 0 : 1;
        Seen &s = seen[p];
        s.plan = &v;
        s.place = pixels_of(v.view.place, size);
        s.picture = picture_size(v.view.place, size, order.settings.resolution_scale);
        // A view that has just changed goes on from nothing: its eye is at the new place at once, so all it shows is of that moment too, or
        // the dashboard round the eye would be a step behind it. The other player's goes on evenly.
        s.fraction = v.view.cut ? 1.0f : order.fraction;
        s.math = math_of(v.view, s.fraction, static_cast<float>(s.place.size.width) / static_cast<float>(s.place.size.height));
        s.around = around_of(v, s.math, p);
    }
    small.clear();
    const bool joins = order.settings.antialiasing == Antialiasing::taa;
    if (!joins) mirror_joined_.forget();
    c.fraction = seen[0].plan ? seen[0].fraction : order.fraction;          // the mirror is the first player's
    for (const ViewPlan &v : step.views) {
        if (v.view.kind != ViewKind::mirror || !step.mirror || !small.empty()) continue;
        Image &image = *step.mirror->image;
        if (image.info().format != formats_.scene) continue;                // of a step before the window became another: the next one has its own
        if (!ensure(c, mirror_depth_, {.format = formats_.depth, .width = image.info().width, .height = image.info().height,
                                       .use = ImageUse::drawn_into | ImageUse::sampled})) continue;
        PlainView m;
        m.plan = &v;
        m.math = math_of(v.view, c.fraction, static_cast<float>(image.info().width) / static_cast<float>(image.info().height));
        if (joins) m.math = mirror_joined_.begin(c, v, m.math, image.extent());
        m.color = &image;
        m.depth = mirror_depth_.get();
        m.around = around_of(v, m.math, 0);
        m.place = 16;
        m.name = "mirror";
        m.shadows = true;
        m.keeps_depth = joins;
        small.push_back(m);
    }
    if (const auto done = draw_plain_views(c, small); !done) return done;
    if (joins && !small.empty()) join_mirror(c, small.front());
    // It is shown on the screen as it is and small on a car's own mirrors: those read its smaller sizes.
    if (!small.empty()) commands.smaller_levels(*small.front().color, small.front().color->extent());

    smoke_ = {};
    for (std::size_t p = 0; p < 2; ++p) {
        const Seen &s = seen[p];
        if (!s.plan) continue;
        c.fraction = s.fraction;
        c.world_depth_to = p == 0 ? order.world_depth_to : nullptr;
        const bool fits = s.picture.width == s.place.size.width && s.picture.height == s.place.size.height;
        const Vec2 corner{static_cast<float>(s.place.x), static_cast<float>(s.place.y)};
        const Rect place{corner, corner + Vec2{static_cast<float>(s.place.size.width), static_cast<float>(s.place.size.height)}};
        if (const auto done = players_[p].draw(c, *s.plan, s.math, s.picture, fits, s.around, p, place); !done) return done;
        const SmokeDrawn &smoke = players_[p].smoke();
        smoke_.all += smoke.all, smoke_.smaller += smoke.smaller, smoke_.views += smoke.views;
        if (p > 0) continue;
        main_size_ = s.picture;
        main_camera_ = s.math.camera;
        if (order.all_depth_to) {
            commands.use(*players_[0].depth(), Use::copied_from);
            commands.copy(*players_[0].depth(), *order.all_depth_to);
            commands.use(*players_[0].depth(), Use::depth_read);
        }
    }

    commands.use(window, Use::color_target, true);
    const ColorTarget target{.image = &window, .clear = true, .alpha = 1};
    commands.begin_pass({.colors = {&target, 1}, .extent = size});
    for (std::size_t p = 0; p < 2; ++p)
        if (seen[p].plan) {
            c.fraction = seen[p].fraction;
            players_[p].compose(c, *seen[p].plan, seen[p].place);
        }
    frame.mark("finish");
    const Extent laid = order.quads_in.width > 0 ? order.quads_in : size;
    draw_quads(c, step.quads, Pipe::quad, {{0, 0}, {static_cast<float>(laid.width), static_cast<float>(laid.height)}}, size);
    commands.end_pass();
    frame.mark("quads");
    return true;
}

} // namespace render
