#include <algorithm>
#include <cmath>
#include <set>

#include "checks.h"
#include "core/testing.h"
#include "import/world/far_scenery.h"

namespace {

bool number(core::Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

struct Wrong {
    int ids = 0, numbers = 0, colours = 0, pictures = 0, classes = 0, levels = 0, laid = 0, clocks = 0, still = 0;
};

// Every texel of a picture in between lies between the two it is made of, as far on the way as its place is.
bool on_the_way(const world::AssetLibrary &a, const world::Material &m, std::size_t number)
{
    const std::size_t of = static_cast<std::size_t>(m.in_between), part = number % of, from = number - part, next = (from + of) % m.pictures.size();
    const world::Texture &t = a[m.pictures[number]], &before = a[m.pictures[from]], &after = a[m.pictures[next]];
    if (t.rgba.size() != before.rgba.size() || t.rgba.size() != after.rgba.size()) return false;
    for (std::size_t i = 0; i < t.rgba.size(); ++i) {
        const double due = before.rgba[i] + (after.rgba[i] - before.rgba[i]) * static_cast<double>(part) / static_cast<double>(of);
        if (std::abs(t.rgba[i] - due) > 0.51) return false;
    }
    return true;
}

// Only the picture on a surface changes, never how it lies there.
bool lie_alike(const world::Texture &a, const world::Texture &b)
{
    return a.wrap_u == b.wrap_u && a.wrap_v == b.wrap_v && a.smooth == b.smooth && a.smooth_when_small == b.smooth_when_small && a.blend_levels == b.blend_levels && a.level_bias == b.level_bias;
}

void look_at(const world::AssetLibrary &a, const world::Material &m, Wrong &wrong)
{
    using enum world::MaterialClass;
    auto known = [&](world::TextureId id) { return id.index < a.textures.size(); };
    wrong.ids += !known(m.texture) || (m.kind == road && !known(m.shine_texture)) || (m.shine_texture.valid() && !known(m.shine_texture));
    for (world::TextureId id : m.pictures) wrong.ids += !known(id);
    for (world::TextureId id : m.pictures) wrong.laid += !lie_alike(a[id], a[m.texture]);
    wrong.pictures += !m.pictures.empty() && m.pictures.front() != m.texture;
    if (m.in_between > 1) {             // each of the data's, then those on the way to the next
        wrong.pictures += m.pictures.size() % static_cast<std::size_t>(m.in_between) != 0 || std::abs(m.pictures_per_second - 60) > 1e-3f;
        for (std::size_t i = 0; i < m.pictures.size(); ++i) wrong.pictures += !on_the_way(a, m, i);
    }
    wrong.classes += m.kind == lit;                                             // only cars and people are
    wrong.classes += !world::is_blended(m.kind) && m.kind != sky && !m.writes_depth;
    wrong.classes += m.kind == cutout && (m.alpha_cut <= 0 || m.gloss_in_alpha);
    wrong.classes += m.kind == decal && m.layer <= 0;
    wrong.classes += m.shine_texture.valid() && (!m.gloss_in_alpha || (m.kind != road && m.kind != blend_add));             // a wet road's shine too goes by its gloss map
    wrong.classes += m.shine_texture.valid() && !a[m.shine_texture].smooth_when_small;
    wrong.classes += m.scroll.step < 0 || !std::isfinite(m.scroll.speed.x) || !std::isfinite(m.scroll.speed.y);
}

void look_at(const world::AssetLibrary &a, const world::Mesh &mesh, Wrong &wrong)
{
    std::size_t next = 0;
    for (const world::Submesh &s : mesh.submeshes) {
        wrong.ids += s.material.index >= a.materials.size() || s.first_index != next || s.index_count == 0 || s.index_count % 3 != 0;
        next = std::size_t{s.first_index} + s.index_count;
        wrong.ids += next > mesh.indices.size() || std::size_t{s.first_vertex} + s.vertex_count > mesh.vertices.size();
        for (std::size_t i = s.first_index; i < std::min(next, mesh.indices.size()); ++i) {
            const std::uint32_t v = mesh.indices[i];
            wrong.ids += v < s.first_vertex || v >= s.first_vertex + s.vertex_count;
        }
    }
    wrong.ids += next != mesh.indices.size();
    for (const world::Vertex &v : mesh.vertices) {
        wrong.numbers += !number(v.position) || !number(v.normal) || !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y);
        for (float c : {v.colour.x, v.colour.y, v.colour.z}) wrong.colours += !(c >= 0 && c <= 2);
        wrong.colours += !(v.colour.w >= 0 && v.colour.w <= 1);
    }
}

void look_at(const world::Texture &t, Wrong &wrong)
{
    wrong.pictures += t.width <= 0 || t.height <= 0 || t.levels < 1 || t.name.empty() || t.rgba.size() != t.level_offset(t.levels);
}

void look_at(const world::AssetLibrary &a, const world::Model &m, Wrong &wrong)
{
    wrong.ids += m.lods.empty();
    float larger = 1e9f;
    for (const world::ModelLod &lod : m.lods) {
        wrong.ids += lod.mesh.index >= a.meshes.size();
        wrong.levels += lod.smallest_size > larger;     // each farther one for smaller sizes
        larger = lod.smallest_size;
    }
    for (world::MeshId page : m.flip_book.meshes) wrong.ids += page.index >= a.meshes.size();
    for (const core::Affine &f : m.motion.frames) wrong.numbers += !number(f.x) || !number(f.y) || !number(f.z) || !number(f.origin);
    wrong.numbers += m.bounds.empty() || !number(m.bounds.low) || !number(m.bounds.high) || !(m.radius > 0);
}

} // namespace

void check_closed(const world::TrackScene &scene)
{
    const world::AssetLibrary &a = scene.assets;
    Wrong wrong;
    for (const world::Material &m : a.materials) look_at(a, m, wrong);
    for (const world::Mesh &m : a.meshes) look_at(a, m, wrong);
    for (const world::Texture &t : a.textures) look_at(t, wrong);
    for (const world::Model &m : a.models) look_at(a, m, wrong);
    CHECK(wrong.ids == 0);
    CHECK(wrong.numbers == 0);
    CHECK(wrong.colours == 0);
    CHECK(wrong.pictures == 0);
    CHECK(wrong.classes == 0);
    CHECK(wrong.levels == 0);
    CHECK(wrong.laid == 0);
    // The water of 21 to 26 goes on in a pause, all other changes are the scene's.
    for (const world::Material &m : a.materials) wrong.clocks += !m.pictures.empty() && m.pictures_in_real_time != (scene.number / 10 == 2 && m.in_between > 1);
    CHECK(wrong.clocks == 0);
    // Running lights: each lamp has a picture of its own, and all of them change.
    std::set<std::uint32_t> changing;
    for (const world::Material &m : a.materials)
        for (std::size_t i = 0; i < m.pictures.size(); i += static_cast<std::size_t>(m.in_between)) changing.insert(a[m.pictures[i]].hash.value);
    for (const world::Material &m : a.materials) wrong.still += m.pictures.empty() && m.texture.valid() && changing.contains(a[m.texture].hash.value);
    CHECK(wrong.still == 0);
    CHECK(std::any_of(a.materials.begin(), a.materials.end(), [](const world::Material &m) { return m.in_between > 1; }));             // there is water on every track

    int bad_instances = 0;
    std::set<std::uint64_t> ids;
    for (const world::Instance &i : scene.instances) {
        bad_instances += i.model.index >= a.models.size() || !(i.previous == i.current) || !number(i.current.origin) || i.id == 0;
        ids.insert(i.id);
    }
    CHECK(bad_instances == 0);
    CHECK(ids.size() == scene.instances.size());

    // the sections share the instances out, and so do each section's boxes
    std::uint32_t next = 0;
    int out_of_place = 0, not_once = 0;
    for (const world::Section &s : scene.sections) {
        out_of_place += s.first_instance != next;
        next += s.instance_count;
        std::vector<int> times(s.instance_count);
        for (const world::Section::Node &node : s.nodes) {
            for (std::uint32_t child : node.nodes) out_of_place += child >= s.nodes.size();
            for (std::uint32_t i : node.instances) {
                const bool inside = i >= s.first_instance && i - s.first_instance < s.instance_count;
                out_of_place += !inside;
                if (inside) ++times[i - s.first_instance];
            }
        }
        not_once += static_cast<int>(std::count_if(times.begin(), times.end(), [](int n) { return n != 1; }));
    }
    CHECK(next == scene.instances.size());
    CHECK(out_of_place == 0);
    CHECK(not_once == 0);
    CHECK(scene.sky && scene.sky->model.index < a.models.size());
    CHECK(!scene.reflection_sky || scene.reflection_sky->model.index < a.models.size());
}

void count_far_things(const world::TrackScene &scene, std::array<int, 5> &counts, std::set<std::string> &copies)
{
    const std::vector<disc::FarThing> things = disc::far_things(scene);
    CHECK(things.size() == scene.instances.size());
    for (const world::Section &s : scene.sections)
        for (std::uint32_t i = s.first_instance; i < s.first_instance + s.instance_count; ++i) {
            if (s.number < world::kFirstFarSection) CHECK(things[i] == disc::FarThing::shown);
            else ++counts[static_cast<std::size_t>(things[i])];
            if (things[i] == disc::FarThing::coarse || things[i] == disc::FarThing::same_points) copies.insert(scene.assets[scene.instances[i].model].name);
        }
}

bool stands_over_another(const world::TrackScene &scene, const world::Instance &instance)
{
    constexpr core::Vec3 kPlace{-1502.95f, 259.22f, 62.58f};
    return scene.assets[instance.model].name.starts_with("XS_S60A") && core::length(instance.current.origin - kPlace) < 0.1f;
}

void check_doubled_sign(const world::TrackScene &scene, const disc::TrackReport &report)
{
    const int track = scene.number, due = track == 61 || track == 62 || track == 64 || track == 65;
    int limits = 0, others = 0;
    for (const world::Instance &i : scene.instances) limits += stands_over_another(scene, i);
    for (const world::Instance &i : scene.instances)
        others += scene.assets[i.model].name.starts_with("XS_BIGDONOTENTER") && core::length(i.current.origin - core::Vec3{-1502.95f, 259.22f, 62.58f}) < 0.1f;
    CHECK(report.under_another == due);
    CHECK(limits == due);
    CHECK(others == 0);
}

void check_own_size(const world::TrackScene &scene, const disc::TrackReport &report)
{
    constexpr core::Vec3 kOverBridge[] = {{-198.24f, -48.5f, 37.96f}, {-113.28f, -35.92f, 42.65f}};
    const int place = scene.number / 10, course = (scene.number % 10 - 1) % 3;         // 4 to 6 are 1 to 3 at another time of the day
    constexpr int kDesert[] = {2, 13, 11}, kIsland[] = {2, 4, 12};
    CHECK(report.unstretched == (place == 4 ? kDesert[course] : place == 6 ? kIsland[course] : 0));
    int signs = 0;
    for (const world::Instance &i : scene.instances) {
        if (!scene.assets[i.model].name.starts_with("XS_SIGNDANGERA")) continue;
        for (const core::Vec3 at : kOverBridge) {
            if (core::length(i.current.origin - at) > 0.1f) continue;
            ++signs;
            const float due = course == 0 ? 1.0f : 1.95f;
            for (const core::Vec3 axis : {i.current.x, i.current.y, i.current.z}) CHECK(std::abs(core::length(axis) - due) < 0.001f);
        }
    }
    CHECK(signs == (place == 6 ? 2 : 0));
}
