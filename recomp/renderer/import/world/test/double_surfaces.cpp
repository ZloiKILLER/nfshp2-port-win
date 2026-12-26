// Which of two surfaces in one plane is on top: by made-up scenes, and at the places of the disc's tracks where two of them were seen to fight.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <string_view>

#include "checks.h"
#include "core/testing.h"
#include "import/world/double_surfaces.h"

namespace {

constexpr float kSize = 10;

struct Made {                           // a scene of level squares
    world::TrackScene scene;

    world::MaterialId material(int order = -8, int layer = 0, bool writes_depth = true)
    {
        world::Material m;
        m.order = order, m.layer = layer, m.writes_depth = writes_depth;
        if (!writes_depth) m.kind = world::MaterialClass::blend_lerp;
        scene.assets.materials.push_back(m);
        return {static_cast<std::uint32_t>(scene.assets.materials.size() - 1)};
    }
    // Squares of kSize whose corners lie at x, one submesh of them all.
    static void add_squares(world::Mesh &mesh, world::MaterialId material, std::initializer_list<core::Vec3> corners)
    {
        world::Submesh s;
        s.material = material;
        s.first_index = static_cast<std::uint32_t>(mesh.indices.size()), s.first_vertex = static_cast<std::uint32_t>(mesh.vertices.size());
        for (const core::Vec3 c : corners) {
            const std::uint32_t v = static_cast<std::uint32_t>(mesh.vertices.size());
            for (const core::Vec3 to : {core::Vec3{0, 0, 0}, {kSize, 0, 0}, {kSize, kSize, 0}, {0, kSize, 0}}) {
                mesh.vertices.push_back({.position = c + to, .normal = {0, 0, 1}});
                s.bounds.add(c + to);
            }
            for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(v + i);
        }
        s.index_count = static_cast<std::uint32_t>(mesh.indices.size()) - s.first_index;
        s.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size()) - s.first_vertex;
        mesh.bounds.join(s.bounds);
        mesh.submeshes.push_back(s);
    }
    world::ModelId model(std::vector<world::Mesh> lods)
    {
        world::Model m;
        for (world::Mesh &mesh : lods) {
            m.bounds.join(mesh.bounds);
            m.lods.push_back({.mesh = world::MeshId{static_cast<std::uint32_t>(scene.assets.meshes.size())}});
            scene.assets.meshes.push_back(std::move(mesh));
        }
        m.radius = 2 * kSize;
        scene.assets.models.push_back(m);
        return {static_cast<std::uint32_t>(scene.assets.models.size() - 1)};
    }
    world::ModelId square(world::MaterialId material, core::Vec3 corner = {})
    {
        world::Mesh mesh;
        add_squares(mesh, material, {corner});
        std::vector<world::Mesh> one;
        one.push_back(std::move(mesh));
        return model(std::move(one));
    }
    void section(int number, std::initializer_list<world::ModelId> models, bool far_copy = false)
    {
        world::Section s{.number = number, .first_instance = static_cast<std::uint32_t>(scene.instances.size()), .instance_count = static_cast<std::uint32_t>(models.size())};
        world::Section::Node all;
        for (const world::ModelId m : models) {
            all.instances.push_back(static_cast<std::uint32_t>(scene.instances.size()));
            scene.instances.push_back({.id = scene.instances.size() + 1, .model = m});
            scene.only_for_zones.push_back(far_copy);
        }
        s.nodes.push_back(all);
        scene.sections.push_back(s);
    }
    disc::DoubleSurfaces order()
    {
        core::JobPool jobs(2);
        return disc::order_double_surfaces(scene, jobs);
    }
    int rank(std::uint32_t instance, std::uint32_t submesh = 0, std::uint32_t lod = 0) const
    {
        const world::SurfaceRanks &r = scene.ranks;
        if (r.first.empty() || r.first[instance] == world::kNone) return 0;
        const world::Model &m = scene.assets[scene.instances[instance].model];
        std::size_t at = r.first[instance] + submesh;
        for (std::uint32_t l = 0; l < lod; ++l) at += scene.assets[m.lods[l].mesh].submeshes.size();
        return r.ranks[at];
    }
};

void later_is_on_top()
{
    Made m;
    const auto one = m.material(), other = m.material();
    m.section(1, {m.square(one), m.square(other), m.square(one, {5, 0, 0}), m.square(one, {50, 0, 0})});
    const disc::DoubleSurfaces found = m.order();
    CHECK(m.rank(0) == 0 && m.rank(1) == 1 && m.rank(2) == 2 && m.rank(3) == 0);
    CHECK(found.raised == 2 && found.highest == 2 && found.split == 0);
}

void order_of_boxes()                   // a box's own things, then its boxes from the last one on
{
    Made m;
    const auto a = m.material();
    m.section(1, {m.square(a), m.square(a), m.square(a)});
    world::Section &s = m.scene.sections.front();
    s.nodes = {{.nodes = {1, 2}, .instances = {2}}, {.instances = {0}}, {.instances = {1}}};
    m.order();
    CHECK(m.rank(2) == 0 && m.rank(1) == 1 && m.rank(0) == 2);
}

void order_of_pictures()                // goes before that of things
{
    Made m;
    m.section(1, {m.square(m.material(-6)), m.square(m.material(-8))});
    m.order();
    CHECK(m.rank(0) == 1 && m.rank(1) == 0);
}

void order_of_sections()                // 90 to 99 first, then by number
{
    Made m;
    const auto a = m.material();
    m.section(7, {m.square(a)});
    m.section(3, {m.square(a)});
    m.section(95, {m.square(a)});
    m.order();
    CHECK(m.rank(2) == 0 && m.rank(1) == 1 && m.rank(0) == 2);
}

void near_and_far()
{
    const auto scene = [](std::initializer_list<int> zone, bool copy) {
        Made m;
        m.section(31, {m.square(m.material(-8))});
        m.section(235, {m.square(m.material(-3))}, copy);
        m.scene.zones.push_back({.number = 1, .sections = zone});
        m.scene.zones.push_back({.number = 2, .sections = {235}});
        m.order();
        return m;
    };
    const Made apart = scene({31}, false);              // only a view of the whole track shows both
    CHECK(apart.rank(0) == 1 && apart.rank(1) == 0);
    const Made together = scene({31, 235}, false);      // the game does
    CHECK(together.rank(0) == 0 && together.rank(1) == 1);
    const Made never = scene({31}, true);               // nobody does
    CHECK(never.rank(0) == 0 && never.rank(1) == 0);
    const Made by_zone = scene({31, 235}, true);
    CHECK(by_zone.rank(1) == 1);
}

void what_is_none()
{
    Made m;
    const auto solid = m.material(), layered = m.material(-8, 1), glass = m.material(0, 0, false), other_glass = m.material(0, 0, false);
    m.section(1, {m.square(solid), m.square(layered), m.square(solid, {0, 0, 0.02f}), m.square(solid, {kSize, 0, 0}), m.square(solid, {0, kSize + 0.5f, 0})});
    m.section(2, {m.square(glass, {100, 0, 0}), m.square(other_glass, {100, 0, 0})});
    const disc::DoubleSurfaces found = m.order();
    CHECK(found.raised == 0 && found.highest == 0);
    for (std::uint32_t i = 0; i < m.scene.instances.size(); ++i) CHECK(m.rank(i) == 0);

    Made glassed;                       // on a wall, it fights with the wall's depth
    glassed.section(1, {glassed.square(glassed.material()), glassed.square(glassed.material(0, 0, false))});
    glassed.order();
    CHECK(glassed.rank(1) == 1);
}

void placed_and_turned()                // back to back, far from the middle of the world and by a hair apart
{
    Made m;
    const auto a = m.material();
    m.section(1, {m.square(a), m.square(a)});
    const core::Affine to = core::translation({-2100.3f, 1733.7f, 81.2f}) * core::rotation_z(0.7f) * core::rotation_x(1.1f);
    m.scene.instances[0].current = to;
    m.scene.instances[1].current = to * core::translation({2, kSize + 1, 0.001f}) * core::rotation_x(core::kPi);
    m.order();
    CHECK(m.rank(0) == 0 && m.rank(1) == 1);
}

void over_itself()
{
    Made m;
    const auto a = m.material(), b = m.material();
    world::Mesh mesh;
    Made::add_squares(mesh, a, {{0, 0, 0}, {5, 0, 0}, {30, 0, 0}, {5, 5, 0}});
    Made::add_squares(mesh, b, {{30, 0, 0}});
    const std::vector<world::Vertex> vertices = mesh.vertices;
    std::vector<std::uint32_t> before = mesh.indices;
    std::vector<world::Mesh> one;
    one.push_back(mesh);
    m.section(1, {m.model(std::move(one))});
    const disc::DoubleSurfaces found = m.order();
    const world::Mesh &now = m.scene.assets.meshes.front();
    CHECK(found.split == 2);
    if (!CHECK(now.submeshes.size() == 4)) return;
    CHECK(m.rank(0, 0) == 0 && m.rank(0, 1) == 1 && m.rank(0, 2) == 2 && m.rank(0, 3) == 1);
    CHECK(now.submeshes[0].index_count == 12 && now.submeshes[1].index_count == 6 && now.submeshes[2].index_count == 6);
    CHECK(now.submeshes[2].material == a && now.submeshes[3].material == b);
    CHECK(now.submeshes[1].bounds.low.x == 5 && now.submeshes[1].bounds.high.x == 5 + kSize);
    std::uint32_t next = 0;
    for (const world::Submesh &s : now.submeshes) {
        CHECK(s.first_index == next);
        next += s.index_count;
    }
    std::vector<std::uint32_t> after = now.indices;
    std::sort(before.begin(), before.end()), std::sort(after.begin(), after.end());
    CHECK(before == after && now.vertices.size() == vertices.size());
}

// The pages of a flip book differ in where their corners are alone, and a cloth goes smoothly from one to the next: none is split by itself.
void flip_books()
{
    Made m;
    const auto a = m.material();
    world::Mesh flat, folded;
    Made::add_squares(flat, a, {{0, 0, 0}, {15, 0, 0}});
    Made::add_squares(folded, a, {{0, 0, 0}, {5, 0, 0}});
    std::vector<world::Mesh> one;
    one.push_back(folded);
    m.section(1, {m.model(std::move(one))});
    m.scene.assets.meshes.push_back(flat);
    m.scene.assets.models.front().flip_book = {.meshes = {world::MeshId{0}, world::MeshId{1}}, .meshes_per_second = 8};
    CHECK(m.order().split == 0 && m.scene.assets.meshes[0].submeshes.size() == m.scene.assets.meshes[1].submeshes.size());
}

void levels_of_detail()
{
    Made m;
    const auto a = m.material();
    world::Mesh fine, coarse;
    Made::add_squares(fine, a, {{100, 0, 0}});
    Made::add_squares(fine, m.material(), {{200, 0, 0}});
    Made::add_squares(coarse, a, {{0, 0, 0}});
    std::vector<world::Mesh> both;
    both.push_back(fine), both.push_back(coarse);
    m.section(1, {m.square(a), m.model(std::move(both))});
    m.order();
    CHECK(m.rank(0) == 0 && m.rank(1, 0, 0) == 0 && m.rank(1, 1, 0) == 0 && m.rank(1, 0, 1) == 1);

    Made turned;                        // what turns to the camera lies in no plane
    const auto t = turned.material();
    turned.section(1, {turned.square(t), turned.square(t)});
    turned.scene.assets.models[1].lods.front().faces_camera = true;
    CHECK(turned.order().raised == 0);
}

// Orders that contradict each other: the near one over the far one, and a chain that says the opposite. Every pair still has two ranks.
void round_about()
{
    Made m;
    m.section(1, {m.square(m.material(-8))});           // A
    m.section(2, {m.square(m.material(-7))});           // B: over A
    m.section(150, {m.square(m.material(-6))});         // C: over B, but A never stands beside it
    m.scene.zones.push_back({.number = 1, .sections = {1, 2}});
    m.scene.zones.push_back({.number = 2, .sections = {2, 150}});
    m.order();
    CHECK(m.rank(0) != m.rank(1) && m.rank(1) != m.rank(2) && m.rank(0) != m.rank(2));
}

void too_many()
{
    Made m;
    const auto a = m.material();
    const world::ModelId s = m.square(a);
    m.section(1, {s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s});
    CHECK(m.order().highest == 17);
    CHECK(m.rank(17) == world::kHighestRank && m.rank(15) == 15 && m.rank(14) == 14);
}

// A second look that knows nothing of cells: some triangles against all others. Counts the pairs in one plane, and those of one rank.
struct Second {
    int pairs = 0, alike = 0;
};
Second look_again(const world::TrackScene &scene, std::size_t some, core::JobPool &jobs)
{
    struct Point {
        double x, y, z;
        Point operator-(Point o) const { return {x - o.x, y - o.y, z - o.z}; }
        double dot(Point o) const { return x * o.x + y * o.y + z * o.z; }
        Point cross(Point o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
        double length() const { return std::sqrt(dot(*this)); }
    };
    struct Flat {
        std::array<Point, 3> points;
        std::uint32_t instance, submesh;
        const world::Material *material;
        Point normal() const { return (points[1] - points[0]).cross(points[2] - points[0]); }
        bool within(Point p, double by) const           // so far from its edges, if it is in its plane
        {
            const Point n = normal();
            for (std::size_t k = 0; k < 3; ++k) {
                const Point edge = points[(k + 1) % 3] - points[k];
                if (edge.cross(p - points[k]).dot(n) < by * edge.length() * n.length()) return false;
            }
            return true;
        }
    };
    std::vector<Flat> all;
    for (std::uint32_t i = 0; i < scene.instances.size(); ++i) {
        const world::ModelLod &lod = scene.assets[scene.instances[i].model].lods.front();
        if (scene.only_for_zones[i] != 0 || lod.faces_camera) continue;
        const world::Mesh &mesh = scene.assets[lod.mesh];
        const core::Affine &a = scene.instances[i].current;
        for (std::uint32_t k = 0; k < mesh.submeshes.size(); ++k) {
            const world::Material &material = scene.assets[mesh.submeshes[k].material];
            for (std::uint32_t t = 0; material.tests_depth && t < mesh.submeshes[k].index_count; t += 3) {
                Flat f{{}, i, k, &material};
                for (std::uint32_t c = 0; c < 3; ++c) {
                    const core::Vec3 p = mesh.vertices[mesh.indices[mesh.submeshes[k].first_index + t + c]].position;
                    f.points[c] = {double{a.x.x} * p.x + double{a.y.x} * p.y + double{a.z.x} * p.z + a.origin.x, double{a.x.y} * p.x + double{a.y.y} * p.y + double{a.z.y} * p.z + a.origin.y,
                                   double{a.x.z} * p.x + double{a.y.z} * p.y + double{a.z.z} * p.z + a.origin.z};
                }
                all.push_back(f);
            }
        }
    }
    const auto rank = [&](const Flat &f) { return scene.ranks.first[f.instance] == world::kNone ? 0 : int{scene.ranks.ranks[scene.ranks.first[f.instance] + f.submesh]}; };
    const std::size_t step = std::max<std::size_t>(all.size() / some, 1);
    std::atomic<int> pairs = 0, alike = 0;
    jobs.parallel_for(all.size() / step, 4, [&](std::size_t first, std::size_t last) {
        for (std::size_t mine = first * step; mine < last * step; mine += step) {
            const Flat &a = all[mine];
            const Point middle{(a.points[0].x + a.points[1].x + a.points[2].x) / 3, (a.points[0].y + a.points[1].y + a.points[2].y) / 3, (a.points[0].z + a.points[1].z + a.points[2].z) / 3};
            Point normal = a.normal();
            const double length = normal.length();
            if (length < 0.05 || !a.within(middle, 0.05)) continue;
            normal = {normal.x / length, normal.y / length, normal.z / length};
            for (std::size_t o = 0; o < all.size(); ++o) {
                const Flat &b = all[o];
                const auto off = [&](std::size_t k) { return std::abs((b.points[k] - middle).dot(normal)) > 0.001; };
                if (off(0) || off(1) || off(2) || o == mine || b.normal().length() < 0.05 || !b.within(middle, 0.05)) continue;
                if (a.material->layer != b.material->layer || !(a.material->writes_depth || b.material->writes_depth)) continue;
                ++pairs;
                alike += rank(a) == rank(b);
            }
        }
    });
    return {pairs, alike};
}

void many_at_random()                   // of all sizes, turned anyhow, some of them moved about in their planes
{
    Made m;
    std::vector<world::ModelId> models;
    const auto a = m.material();
    std::uint32_t state = 1;
    const auto random = [&](float from, float to) {
        state = state * 1664525u + 1013904223u;
        return from + (to - from) * static_cast<float>(state >> 8) / 16777216.0f;
    };
    models.push_back(m.square(a));
    m.section(1, {});
    for (int plane = 0; plane < 60; ++plane) {
        const core::Affine place = core::translation({random(-900, 900), random(-900, 900), random(-50, 90)}) * core::rotation_z(random(0, 6)) * core::rotation_x(random(0, 3));
        for (int k = 0; k < 6; ++k) {
            const float size = std::exp(random(-3, 4));
            core::Affine way = core::translation({random(-8, 8), random(-8, 8), 0}) * core::rotation_z(random(0, 6));
            way.x = way.x * size, way.y = way.y * size;
            const core::Affine now = place * way;
            m.scene.instances.push_back({.id = m.scene.instances.size() + 1, .model = models.front(), .previous = now, .current = now});
            m.scene.only_for_zones.push_back(0);
        }
    }
    m.scene.sections.front().nodes.clear();
    m.scene.sections.front().instance_count = static_cast<std::uint32_t>(m.scene.instances.size());
    m.order();
    core::JobPool jobs(2);
    const Second second = look_again(m.scene, 720, jobs);
    CHECK(second.pairs > 200 && second.alike == 0);
}

struct Place {                          // where the picture was seen to change with a camera shaken by less than a millimetre
    std::initializer_list<int> tracks;
    int section;
    std::string_view model;
};
const Place kPlaces[] = {
    {{13, 16}, 31, "XT_FORESTLINE_00"},                 // the far one, 235, lies under it
    {{61, 64}, 21, "XT_TREELINEPALMSSOLID_M"},
    {{62, 63, 65, 66}, 68, "XT_TREELINEPALMS_L1B_00"},
    {{21, 23}, 43, "XW_POWERLINE_1_00"},
    {{21, 22}, 51, "XW_POWERLINE_1_00"},
    {{41, 43, 44}, 12, "OVERPA10113"},
    {{32, 33, 35, 36}, 73, "XT_TREEWALL_MA_00"},
    {{32, 33}, 52, "XT_MEDI_MA_00"},
    {{62}, 75, "ST_COMPLEX1_77"},
    {{62}, 76, "ST_COMPLEX04_77"},
    {{62}, 56, "XT_TREELINEPALMSSOLID_L"},
    {{62}, 53, "XW_NLAVATALL_6M_1_00"},
};
const Place kPairs[] = {                // one of the two is raised
    {{62, 63, 66}, 75, "TRN_SECTION70_SIDEWALKS TRN_SECTION70_UNDERROAD"},
    {{62, 63, 65, 66}, 78, "SIDEWALKSIDE_CHOP1 TRN_SECTION70_UNDERROAD"},
};

int raised_in(const world::TrackScene &scene, int section, std::string_view models)
{
    int raised = 0;
    for (const world::Section &s : scene.sections)
        for (std::uint32_t i = s.first_instance; s.number == section && i < s.first_instance + s.instance_count; ++i) {
            const world::Model &m = scene.assets[scene.instances[i].model];
            if (models.find(m.name) == std::string_view::npos || i >= scene.ranks.first.size() || scene.ranks.first[i] == world::kNone) continue;
            const std::uint8_t *rank = &scene.ranks.ranks[scene.ranks.first[i]];
            raised += std::any_of(rank, rank + scene.assets[m.lods.front().mesh].submeshes.size(), [](std::uint8_t r) { return r > 0; });
        }
    return raised;
}

} // namespace

void check_order_of_doubles()
{
    later_is_on_top();
    order_of_boxes();
    order_of_pictures();
    order_of_sections();
    near_and_far();
    what_is_none();
    placed_and_turned();
    over_itself();
    flip_books();
    levels_of_detail();
    round_about();
    too_many();
    many_at_random();
}

void check_doubles(const world::TrackScene &scene, const disc::TrackReport &report, core::JobPool &jobs, int &pairs_seen_again)
{
    CHECK(scene.only_for_zones.size() == scene.instances.size() && scene.ranks.first.size() == scene.instances.size());
    CHECK(report.doubles.highest <= world::kHighestRank && report.doubles.raised > 0);
    int out = 0;
    for (std::size_t i = 0; i < scene.ranks.first.size(); ++i) {
        if (scene.ranks.first[i] == world::kNone) continue;
        std::size_t end = scene.ranks.first[i];
        for (const world::ModelLod &l : scene.assets[scene.instances[i].model].lods) end += scene.assets[l.mesh].submeshes.size();
        out += end > scene.ranks.ranks.size();
    }
    CHECK(out == 0);
    for (const auto *places : {std::begin(kPlaces), std::begin(kPairs)})
        for (const Place *p = places; p != (places == kPlaces ? std::end(kPlaces) : std::end(kPairs)); ++p)
            if (std::ranges::find(p->tracks, scene.number) != p->tracks.end() && !CHECK(raised_in(scene, p->section, p->model) > 0))
                std::printf("  track %d, section %d, %s\n", scene.number, p->section, p->model.data());
    if (scene.direction == world::Direction::forward) {
        const Second second = look_again(scene, 1500, jobs);
        CHECK(second.alike == 0);
        pairs_seen_again += second.pairs;
    }
    if (scene.number == 13) CHECK(raised_in(scene, 235, "XT_FORESTLINE_00") == 0);
}
