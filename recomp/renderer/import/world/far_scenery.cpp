#include "import/world/far_scenery.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace disc {
namespace {

constexpr float kSameAcross = 1, kSameUp = 15;          // metres
constexpr float kBoxesApart = 20;                       // up and down, that a coarse copy may lie from what it copies
constexpr float kClose = 2, kUnder = 0.5f;
constexpr float kNothing = -std::numeric_limits<float>::infinity();

struct Shape {
    std::vector<core::Vec3> points;
    std::vector<std::uint32_t> corners;                 // three a triangle
};

// The nearest LOD, where it stands. Empty: turned to the camera, it has no place of its own.
Shape shape_of(const world::TrackScene &scene, const world::Instance &instance)
{
    Shape s;
    const world::Model &model = scene.assets[instance.model];
    const auto lod = std::find_if(model.lods.begin(), model.lods.end(), [](const world::ModelLod &l) { return l.mesh.valid(); });
    if (lod == model.lods.end() || lod->faces_camera) return s;
    const world::Mesh &mesh = scene.assets.meshes[lod->mesh.index];
    s.points.reserve(mesh.vertices.size());
    for (const world::Vertex &v : mesh.vertices) s.points.push_back(instance.current.point(v.position));
    s.corners = mesh.indices;
    return s;
}

std::uint64_t mixed(std::uint64_t key, std::uint64_t value) { return (key ^ value) * 1099511628211ull; }

// Things by their model, flags and the square metre they stand on.
class SameThings {
public:
    explicit SameThings(const world::TrackScene &scene) : scene_(scene) {}
    void add(std::uint32_t instance) { at_[key(scene_.instances[instance], 0, 0)].push_back(instance); }
    bool has(const world::Instance &i) const
    {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const auto found = at_.find(key(i, dx, dy));
                if (found == at_.end()) continue;
                for (const std::uint32_t n : found->second) {
                    const world::Instance &other = scene_.instances[n];
                    const core::Vec3 way = other.current.origin - i.current.origin;
                    if (name(other) == name(i) && other.flags.bits == i.flags.bits && std::abs(way.x) <= kSameAcross && std::abs(way.y) <= kSameAcross && std::abs(way.z) <= kSameUp)
                        return true;
                }
            }
        return false;
    }

private:
    const std::string &name(const world::Instance &i) const { return scene_.assets[i.model].name; }
    std::uint64_t key(const world::Instance &i, int dx, int dy) const
    {
        const auto cell = [](float v, int more) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v)) + more); };
        return mixed(mixed(mixed(std::hash<std::string>{}(name(i)), i.flags.bits), cell(i.current.origin.x, dx)), cell(i.current.origin.y, dy));
    }

    const world::TrackScene &scene_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> at_;
};

std::uint64_t point_key(core::Vec3 p, int dx, int dy, int dz)
{
    const auto part = [](float v, int more) { return static_cast<std::uint64_t>(std::llround(static_cast<double>(v) * 100) + more) & 0x1fffff; };
    return part(p.x, dx) | part(p.y, dy) << 21 | part(p.z, dz) << 42;
}

bool all_points_in(const Shape &mine, const std::vector<const Shape *> &others)
{
    std::unordered_set<std::uint64_t> there;
    for (const Shape *o : others)
        for (const core::Vec3 p : o->points) there.insert(point_key(p, 0, 0, 0));
    const auto has = [&](core::Vec3 p) {
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (there.contains(point_key(p, dx, dy, dz))) return true;
        return false;
    };
    return std::all_of(mine.points.begin(), mine.points.end(), has);
}

// Things seen from straight above: the highest point over the middle of each cell.
struct Above {
    float x = 0, y = 0, cell = 1;
    int across = 0, along = 0;
    std::vector<float> tops;

    explicit Above(const core::Aabb &box)
    {
        const core::Vec3 size = box.high - box.low;
        cell = size.x > 600 || size.y > 600 ? 2.0f : 1.0f;
        do {
            across = static_cast<int>((size.x + 4) / cell) + 1, along = static_cast<int>((size.y + 4) / cell) + 1;
            cell *= 2;
        } while (static_cast<std::int64_t>(across) * along > 4000000);
        cell /= 2;
        x = box.low.x - 2, y = box.low.y - 2;
        tops.assign(static_cast<std::size_t>(across) * static_cast<std::size_t>(along), kNothing);
    }
    void add(const Shape &s)
    {
        for (std::size_t k = 0; k + 2 < s.corners.size(); k += 3) {
            const core::Vec3 a = s.points[s.corners[k]], b = s.points[s.corners[k + 1]], c = s.points[s.corners[k + 2]];
            const auto first = [&](float v, float from) { return std::max(0, static_cast<int>(std::ceil((v - from) / cell - 0.5f))); };
            const auto last = [&](float v, float from, int count) { return std::min(count - 1, static_cast<int>(std::floor((v - from) / cell - 0.5f))); };
            const int i0 = first(std::min({a.x, b.x, c.x}), x), i1 = last(std::max({a.x, b.x, c.x}), x, across);
            const int j0 = first(std::min({a.y, b.y, c.y}), y), j1 = last(std::max({a.y, b.y, c.y}), y, along);
            const double d = (double{b.y} - c.y) * (double{a.x} - c.x) + (double{c.x} - b.x) * (double{a.y} - c.y);
            if (i0 > i1 || j0 > j1 || std::abs(d) < 1e-9) continue;
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    const double px = x + (i + 0.5) * cell - c.x, py = y + (j + 0.5) * cell - c.y;
                    const double u = ((double{b.y} - c.y) * px + (double{c.x} - b.x) * py) / d, v = ((double{c.y} - a.y) * px + (double{a.x} - c.x) * py) / d, w = 1 - u - v;
                    if (u < -1e-6 || v < -1e-6 || w < -1e-6) continue;
                    float &top = tops[static_cast<std::size_t>(j) * static_cast<std::size_t>(across) + static_cast<std::size_t>(i)];
                    top = std::max(top, static_cast<float>(u * a.z + v * b.z + w * c.z));
                }
        }
    }
};

bool coarse_copy(const Shape &mine, const core::Aabb &box, const std::vector<const Shape *> &others)
{
    Above far(box), near(box);
    far.add(mine);
    for (const Shape *o : others) near.add(*o);
    std::size_t cells = 0, close = 0, under = 0;
    for (std::size_t k = 0; k < far.tops.size(); ++k) {
        if (far.tops[k] == kNothing) continue;
        ++cells;
        if (near.tops[k] == kNothing) continue;
        close += std::abs(near.tops[k] - far.tops[k]) <= kClose;
        under += near.tops[k] - far.tops[k] > kUnder;
    }
    return cells > 0 && close * 10 >= cells * 4 && under * 10 >= cells * 2;
}

} // namespace

std::vector<FarThing> far_things(const world::TrackScene &scene)
{
    std::vector<FarThing> out(scene.instances.size(), FarThing::shown);
    std::unordered_set<int> listed;
    for (const world::Zone &z : scene.zones) listed.insert(z.sections.begin(), z.sections.end());

    std::vector<const world::Section *> sections;
    for (const world::Section &s : scene.sections) sections.push_back(&s);
    std::stable_sort(sections.begin(), sections.end(), [](const auto *a, const auto *b) { return a->number < b->number; });

    SameThings shown(scene);
    std::vector<std::uint32_t> near, far;
    for (const world::Section *s : sections) {
        const std::uint32_t end = s->first_instance + s->instance_count;
        const bool is_far = s->number >= world::kFirstFarSection, seen = !is_far || listed.contains(s->number);
        // against the sections before it only: two alike in one section are the data's
        for (std::uint32_t i = s->first_instance; i < end; ++i) {
            if (!seen) out[i] = FarThing::not_listed;
            else if (is_far && shown.has(scene.instances[i])) out[i] = FarThing::twin;
            else if (is_far) far.push_back(i);
            if (s->number < world::kFirstEverywhereSection) near.push_back(i);
        }
        if (seen)
            for (std::uint32_t i = s->first_instance; i < end; ++i) shown.add(i);
    }

    std::vector<core::Aabb> boxes(scene.instances.size());
    for (const auto *list : {&near, &far})
        for (const std::uint32_t i : *list) boxes[i] = core::transformed(scene.assets[scene.instances[i].model].bounds, scene.instances[i].current);
    std::unordered_map<std::uint32_t, Shape> shapes;    // of the near ones, made once
    std::vector<const Shape *> others;
    for (const std::uint32_t i : far) {
        const core::Aabb &box = boxes[i];
        others.clear();
        for (const std::uint32_t n : near) {
            const core::Aabb &b = boxes[n];
            if (b.high.x < box.low.x || b.low.x > box.high.x || b.high.y < box.low.y || b.low.y > box.high.y || b.high.z < box.low.z - kBoxesApart ||
                b.low.z > box.high.z + kBoxesApart)
                continue;
            if ((scene.instances[n].flags.bits & ~scene.instances[i].flags.bits) != 0) continue;            // where the near one is left out the far one is needed
            auto known = shapes.find(n);
            if (known == shapes.end()) known = shapes.emplace(n, shape_of(scene, scene.instances[n])).first;
            if (!known->second.corners.empty()) others.push_back(&known->second);
        }
        if (others.empty()) continue;
        const Shape mine = shape_of(scene, scene.instances[i]);
        if (mine.corners.empty()) continue;
        if (all_points_in(mine, others)) out[i] = FarThing::same_points;
        else if (coarse_copy(mine, box, others)) out[i] = FarThing::coarse;
    }
    return out;
}

} // namespace disc
