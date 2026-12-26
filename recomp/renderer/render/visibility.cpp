// The rules themselves (sections by zone, the LOD) are here; the tree of boxes is not used yet: each instance is tested by its ball.
#include "render/visibility.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace render {
namespace {

bool inside(const std::vector<core::Vec2> &outline, core::Vec2 p)
{
    bool in = false;
    for (std::size_t i = 0, j = outline.size() - 1; i < outline.size(); j = i++) {
        const core::Vec2 a = outline[i], b = outline[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}

bool section_drawn(const world::Zone *zone, int number)
{
    if (!zone) return number < world::kFirstFarSection;
    if (number >= world::kFirstEverywhereSection && number < world::kFirstFarSection) return true;
    return std::find(zone->sections.begin(), zone->sections.end(), number) != zone->sections.end();
}

} // namespace

const world::Zone *zone_at(const world::TrackScene &scene, core::Vec3 position)
{
    for (const world::Zone &z : scene.zones)
        if (z.outline.size() >= 3 && inside(z.outline, {position.x, position.y})) return &z;
    return nullptr;
}

int choose_lod(const world::Model &model, const world::Camera &camera, core::Vec3 position, float lod_scale)
{
    const float size = world::seen_size(camera, position, model.radius) * lod_scale;
    if (size < world::kSmallestDrawn) return -1;
    for (std::size_t i = 0; i < model.lods.size(); ++i)
        if (model.lods[i].mesh.valid() && size >= model.lods[i].smallest_size) return static_cast<int>(i);
    return -1;
}

void find_visible_scenery(const world::TrackScene &scene, const world::Camera &previous, const world::Camera &current,
                          const VisibilityRules &rules, std::vector<VisibleInstance> &out)
{
    out.clear();
    const auto frame_of = [&rules](world::Camera c) {
        if (rules.farthest > 0) c.far_distance = rules.farthest;
        return core::frustum_of(world::world_to_clip(c, rules.aspect));
    };
    const core::Frustum before = frame_of(previous), now = frame_of(current);
    const world::Zone *zone = zone_at(scene, current.position), *zone_before = zone_at(scene, previous.position);
    auto seen = [&](const core::Aabb &b) { return core::overlap(now, b) != core::Overlap::outside || core::overlap(before, b) != core::Overlap::outside; };
    std::vector<std::pair<float, VisibleInstance>> found;
    for (const world::Section &s : scene.sections) {
        if (!rules.whole_track && !section_drawn(zone, s.number) && !section_drawn(zone_before, s.number)) continue;
        if (!s.bounds.empty() && !seen(s.bounds)) continue;
        found.clear();
        for (std::uint32_t i = s.first_instance; i < s.first_instance + s.instance_count; ++i) {
            const world::Instance &instance = scene.instances[i];
            if ((instance.flags.bits & rules.leave_out.bits) != 0) continue;
            if (i < rules.hidden.size() && rules.hidden[i] != 0) continue;
            if (rules.whole_track && i < rules.only_for_zones.size() && rules.only_for_zones[i] != 0) continue;
            const world::Model &model = scene.assets[instance.model];
            if (!seen(core::transformed(model.bounds, instance.current))) continue;
            const int lod = choose_lod(model, current, instance.current.origin, rules.lod_scale);
            if (lod < 0) continue;
            found.push_back({core::length(instance.current.origin - current.position), {i, static_cast<std::uint32_t>(lod)}});
        }
        // Two things at one place have one distance: by their number then, for the sorting leaves equals in any order, another one each step.
        std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first || (a.first == b.first && a.second.index < b.second.index); });
        for (const auto &f : found) out.push_back(f.second);
    }
}

} // namespace render
