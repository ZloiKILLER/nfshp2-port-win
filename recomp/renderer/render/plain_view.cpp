#include "render/plain_view.h"

#include <algorithm>

#include "render/ground_shades.h"
#include "render/shadows.h"
#include "render/surface_draws.h"

namespace render {

core::Result<bool> draw_plain_views(PictureContext &c, std::span<const PlainView> views)
{
    if (views.empty()) return true;
    std::vector<std::vector<ObjectRecord>> movers;
    std::vector<CullJob> jobs;
    for (const PlainView &v : views) movers.push_back(place_movers(c, *v.plan, v.math.camera.position));
    for (std::size_t i = 0; i < views.size(); ++i)
        jobs.push_back({.step = &c.step, .plan = views[i].plan, .view = cull_view(views[i].math, views[i].color->extent(), 0), .movers = movers[i],
                        .count = static_cast<std::uint32_t>(views[i].plan->candidates.size()), .mode = CullMode::frame, .place = views[i].place});
    const auto done = c.cull_on_card ? c.culling.on_the_card(c.frame, c.commands, jobs, c.slides, *c.black) : c.culling.on_the_processor(c.frame, c.commands, jobs, c.slides, c.told);
    if (!done) return core::Error{done.error()};
    const std::vector<CulledDraws> &culled = *done;
    c.frame.mark("cull");
    SurfaceDraws draws(c.step, c.skinned, c.commands);
    for (std::size_t i = 0; i < views.size(); ++i) {
        const PlainView &v = views[i];
        const ViewPlan &plan = *v.plan;
        const bool faces = v.color->info().layers > 1, shaded = v.shadows && (c.shadows.any() || !c.step.ground_shades.empty());
        c.commands.use(*v.color, Use::color_target, !faces);
        c.commands.use(*v.depth, Use::depth_target, true);
        ColorTarget target{.image = v.color, .layer = v.layer, .clear = true};
        c.commands.begin_pass({.colors = {&target, 1}, .depth = v.depth, .clear_depth = true, .keep_depth = shaded || v.keeps_depth, .extent = v.color->extent()});
        const Set seen_from = view_set(c, view_data(v.math, plan.view.fog, v.color->extent(), c.fraction, c.seconds, v.around.axes), v.around, shaded ? v.depth : nullptr);
        draws.look_from(seen_from);
        // The cars hide much of the rest, so they come first; but where shadows are laid the marks in the stencil must be of what is seen.
        auto cars = [&] {
            draws.draw(plan, Part::cars, culled[i]);
            draws.solid_effects(plan);
        };
        if (!shaded) cars();
        for (const Part part : {Part::world, Part::moving, Part::sky}) draws.draw(plan, part, culled[i]);
        draws.draw(plan, plan.see_through_world, culled[i], false);
        if (shaded) {
            cars();
            c.commands.end_pass();
            c.commands.use(*v.color, Use::color_target);
            c.commands.use(*v.depth, Use::depth_read);
            target.clear = false;
            c.commands.begin_pass({.colors = {&target, 1}, .depth = v.depth, .writes_depth = false, .extent = v.color->extent()});
            draws.look_from(seen_from, false);
            lay_ground_shades(c.frame, c.commands, c.step, c.fraction, v.math, v.color->extent(), only_in(plan.view.kind));
            c.shadows.lay(c.frame, c.commands, v.math, *v.depth, plan.view.kind == ViewKind::mirror ? kMirrorShown : 1.0f, only_in(plan.view.kind));
            draws.look_from(seen_from, false);      // so small, water may show what is under it
        }
        draws.draw(plan, plan.see_through, culled[i], false);
        c.commands.end_pass();
        if (v.keeps_depth) c.commands.use(*v.depth, Use::depth_read);
        c.frame.mark(v.name);
    }
    for (const PlainView &v : views) c.commands.use(*v.color, Use::sampled);
    return true;
}

void Surroundings::collect(PictureContext &c, std::uint8_t player, std::vector<PlainView> &out)
{
    const Quality quality = c.settings.reflections;
    if (quality == Quality::off || c.step.number == last_) return;
    std::array<const ViewPlan *, 6> faces{};
    bool jumped = false;
    for (const ViewPlan &v : c.step.views)
        if (v.view.kind == ViewKind::reflection_face && v.view.player == player) {
            faces[cube_layer(v.view.face)] = &v;
            jumped = jumped || v.view.cut;
        }
    if (std::all_of(faces.begin(), faces.end(), [](const ViewPlan *v) { return !v; })) return;
    last_ = c.step.number;

    const std::uint32_t size = quality == Quality::high ? 256 : quality == Quality::medium ? 128 : 64;
    const Image *before = cube_.get();
    if (!ensure(c, cube_, {.format = c.formats.scene, .width = size, .height = size, .layers = 6, .cube = true, .use = ImageUse::drawn_into | ImageUse::sampled}) ||
        !ensure(c, depth_, {.format = c.formats.depth, .width = size, .height = size, .use = ImageUse::drawn_into})) {
        has_ = {};
        return;
    }
    if (cube_.get() != before || jumped) has_ = {};

    // all of them at first; then a few a step, in turn, where the card is spared
    const std::size_t a_step = quality == Quality::high ? 6 : quality == Quality::medium ? 3 : 2;
    std::size_t taken = 0;
    for (std::size_t k = 0; k < 6; ++k) {
        const std::size_t i = (next_ + k) % 6;
        if (!faces[i] || (has_[i] && taken >= a_step)) continue;
        ++taken;
        has_[i] = true;
        PlainView v;
        v.plan = faces[i];
        v.math = math_of_face(faces[i]->view, true, 1);
        v.color = cube_.get();
        v.depth = depth_.get();
        v.layer = static_cast<std::uint32_t>(i);
        v.place = player * 8u + i;
        v.name = "surroundings";
        out.push_back(v);
        car_ = car_axes(faces[i]->view.face, faces[i]->view.current);
    }
    next_ = (next_ + a_step) % 6;
}

Around Surroundings::seen_by(const PictureContext &c, const Axes &camera) const
{
    if (!cube_ || c.settings.reflections == Quality::off || std::none_of(has_.begin(), has_.end(), [](bool b) { return b; })) return {};
    c.frame.keep(cube_);
    auto in_the_car = [&](Vec3 v) { return Vec3{core::dot(v, car_.x), core::dot(v, car_.y), core::dot(v, car_.z)}; };
    // High follows the curve of the body in every pixel; below it the reflection keeps to the panels, as the game's does.
    return {cube_, {c.settings.reflections == Quality::high ? LooksBy::pixel : LooksBy::corner, camera, {in_the_car(camera.right), in_the_car(camera.down), in_the_car(camera.ahead)}}};
}

} // namespace render
