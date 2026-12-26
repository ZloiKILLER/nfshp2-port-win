#include "import/world/double_surfaces.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numeric>
#include <tuple>
#include <unordered_set>

namespace disc {
namespace {

constexpr double kGap = 0.003;                          // metres between two surfaces that are still in one plane
constexpr double kLeastArea = 0.002;                    // square metres they share
constexpr float kAlike = 0.9998f;                       // the cosine of the angle between them
constexpr float kLean = 0.02f;                          // and its sine, and a little more

struct Point {
    double x = 0, y = 0, z = 0;
};
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Point operator*(Point a, double k) { return {a.x * k, a.y * k, a.z * k}; }
double dot(Point a, Point b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Point cross(Point a, Point b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

Point placed(const core::Affine &a, core::Vec3 p)       // a track is kilometres wide: floats would be off by a third of a millimetre
{
    return {a.origin.x + double{a.x.x} * p.x + double{a.y.x} * p.y + double{a.z.x} * p.z, a.origin.y + double{a.x.y} * p.x + double{a.y.y} * p.y + double{a.z.y} * p.z,
            a.origin.z + double{a.x.z} * p.x + double{a.y.z} * p.y + double{a.z.z} * p.z};
}

core::Vec3 rounded(Point p) { return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}; }
Point exact(core::Vec3 v) { return {v.x, v.y, v.z}; }

struct Triangle {
    std::array<core::Vec3, 3> corners;
    core::Vec3 normal;
    std::uint32_t node = 0;             // what it is a part of
    std::int16_t layer = 0;             // of its material: another layer is nearer by itself
    bool writes_depth = true;

    Point point(std::size_t k) const { return exact(corners[k]); }
    core::Aabb box() const              // and a little more
    {
        constexpr float kMore = static_cast<float>(kGap) + 0.0005f;
        core::Aabb b;
        for (const core::Vec3 c : corners) b.add(c);
        const core::Vec3 more{kMore, kMore, kMore};
        return {b.low - more, b.high + more};
    }
};

// A track has a million and more, in blocks that need no owner (core/big_block.h).
class Triangles {
public:
    std::size_t size() const { return size_; }
    const Triangle &operator[](std::size_t i) const { return blocks_[i >> kShift][i & (kBlock - 1)]; }
    void add(const Triangle &t)
    {
        if ((size_ & (kBlock - 1)) == 0) blocks_.emplace_back().reserve(size_ == 0 ? 0 : kBlock);
        blocks_.back().push_back(t);
        ++size_;
    }

private:
    static constexpr unsigned kShift = 16;
    static constexpr std::size_t kBlock = std::size_t{1} << kShift;
    std::vector<std::vector<Triangle>> blocks_;
    std::size_t size_ = 0;
};

// Those with an area.
template <class Add>
void add_triangle(const Add &add, const std::array<Point, 3> &points, std::uint32_t node, const world::Material &material)
{
    Triangle t;
    for (std::size_t k = 0; k < 3; ++k) t.corners[k] = rounded(points[k]);
    const Point n = cross(points[1] - points[0], points[2] - points[0]);
    const double twice_the_area = std::sqrt(dot(n, n));
    if (!(twice_the_area >= 2 * kLeastArea) || !(twice_the_area < 1e9)) return;             // a spoilt file's
    t.normal = rounded(n * (1 / twice_the_area));
    t.node = node;
    t.layer = static_cast<std::int16_t>(material.layer);
    t.writes_depth = material.writes_depth;
    add(t);
}

// Whether they lie over each other: the part of b that is over a, seen along a's normal, is large enough and nowhere farther than kGap.
bool in_one_plane(const Triangle &a, const Triangle &b)
{
    const std::array<Point, 3> pa{a.point(0), a.point(1), a.point(2)}, pb{b.point(0), b.point(1), b.point(2)};
    const Point na = exact(a.normal), nb = exact(b.normal), edge = pa[1] - pa[0], x = edge * (1 / std::sqrt(dot(edge, edge))), y = cross(na, x);
    struct Flat {
        double x, y;
    };
    const auto flat = [&](Point p) { return Flat{dot(p - pa[0], x), dot(p - pa[0], y)}; };
    std::array<Flat, 9> shape{flat(pb[0]), flat(pb[1]), flat(pb[2])}, next;
    std::size_t corners = 3;
    const std::array<Flat, 3> of{flat(pa[0]), flat(pa[1]), flat(pa[2])};
    for (std::size_t e = 0; e < 3; ++e) {
        const Flat p = of[e], q = of[(e + 1) % 3];
        const auto side = [&](Flat r) { return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x); };
        std::size_t count = 0;
        for (std::size_t k = 0; k < corners; ++k) {
            const Flat c = shape[k], d = shape[(k + 1) % corners];
            const double here = side(c), there = side(d);
            if (here >= 0) next[count++] = c;
            if ((here >= 0) != (there >= 0)) {
                const double part = here / (here - there);
                next[count++] = {c.x + (d.x - c.x) * part, c.y + (d.y - c.y) * part};
            }
        }
        shape = next, corners = count;
        if (corners < 3) return false;
    }
    double twice_the_area = 0;
    for (std::size_t k = 0; k < corners; ++k) {
        const Flat c = shape[k], d = shape[(k + 1) % corners];
        twice_the_area += c.x * d.y - c.y * d.x;
    }
    if (std::abs(twice_the_area) < 2 * kLeastArea) return false;
    const double lean = std::abs(dot(na, nb));
    for (std::size_t k = 0; k < corners; ++k) {
        const Point p{pa[0].x + x.x * shape[k].x + y.x * shape[k].y, pa[0].y + x.y * shape[k].x + y.y * shape[k].y, pa[0].z + x.z * shape[k].x + y.z * shape[k].y};
        if (std::abs(dot(nb, pb[0] - p)) > kGap * lean) return false;
    }
    return true;
}

using Edge = std::pair<std::uint32_t, std::uint32_t>;   // the lower one, the one over it

// Triangles by where they are. Each lies in cells of its own size, so in eight at most; a cell has its triangles in the order of how far from
// its middle their planes are.
class Cells {
public:
    static constexpr int kSmallest = 1, kLargest = 15;  // 2 metres to 32 kilometres: powers of two

    static int level_of(const Triangle &t)
    {
        const core::Vec3 across = t.box().half_size() * 2;
        const float size = std::max({across.x, across.y, across.z});
        return std::clamp(static_cast<int>(std::ceil(std::log2(size))), kSmallest, kLargest);
    }

    Cells(const Triangles &all, core::JobPool &jobs) : all_(all)
    {
        const std::size_t pieces = (all.size() + kGrain - 1) / kGrain;
        std::vector<std::vector<In>> lists(pieces * kParts);
        std::vector<unsigned> levels(pieces);
        jobs.parallel_for(all.size(), kGrain, [&](std::size_t first, std::size_t last) {
            for (std::size_t i = first; i < last; ++i) {
                const Triangle &t = all[i];
                const int level = level_of(t);
                levels[i / kGrain] |= 1u << level;
                each_cell(t, level, [&](std::uint64_t cell, float away) {
                    lists[i / kGrain * kParts + part_of(cell)].push_back(
                        {cell, {away, t.normal, static_cast<std::uint32_t>(i)}});
                });
            }
        });
        for (const unsigned l : levels) levels_ |= l;
        jobs.parallel_for(kParts, 1, [&](std::size_t first, std::size_t last) {
            std::vector<In> in;
            for (std::size_t n = first; n < last; ++n) {
                in.clear();
                for (std::size_t p = 0; p < pieces; ++p) {
                    std::vector<In> &list = lists[p * kParts + n];
                    in.insert(in.end(), list.begin(), list.end());
                    list = {};
                }
                std::sort(in.begin(), in.end(), [](const In &a, const In &b) { return std::tie(a.cell, a.plane.away, a.plane.triangle) < std::tie(b.cell, b.plane.away, b.plane.triangle); });
                Part &part = parts_[n];
                part.planes.reserve(in.size());
                for (const In &i : in) {
                    if (part.cells.empty() || part.cells.back().cell != i.cell) part.cells.push_back({i.cell, static_cast<std::uint32_t>(part.planes.size()), 0});
                    part.planes.push_back(i.plane);
                    ++part.cells.back().count;
                }
                std::size_t slots = 4;
                while (slots < part.cells.size() * 2) slots *= 2;
                part.slots.assign(slots, 0);
                for (std::uint32_t c = 0; c < part.cells.size(); ++c) {
                    std::size_t at = slot_of(part.cells[c].cell, slots);
                    while (part.slots[at] != 0) at = (at + 1) & (slots - 1);
                    part.slots[at] = c + 1;
                }
            }
        });
    }

    // Calls near(other) for the triangles that may lie in the plane of number i, of its size or larger; of its size only those before it.
    template <class Near>
    void look_round(std::uint32_t i, const Near &near) const
    {
        const Triangle &t = all_[i];
        const core::Aabb box = t.box();
        const int own = level_of(t);
        for (int level = own; level <= kLargest; ++level) {
            if ((levels_ >> level & 1) == 0) continue;
            const float window = static_cast<float>(kGap) + kReach * std::ldexp(1.0f, level) * kLean;
            each_cell(t, level, [&](std::uint64_t cell, float away) {
                const Part &part = parts_[part_of(cell)];
                const Cell *found = nullptr;
                for (std::size_t at = slot_of(cell, part.slots.size()); part.slots[at] != 0; at = (at + 1) & (part.slots.size() - 1))
                    if (part.cells[part.slots[at] - 1].cell == cell) {
                        found = &part.cells[part.slots[at] - 1];
                        break;
                    }
                if (!found) return;
                const Plane *end = part.planes.data() + found->first + found->count;
                const Plane *p = std::lower_bound(end - found->count, end, away - window, [](const Plane &a, float least) { return a.away < least; });
                for (; p != end && p->away <= away + window; ++p) {
                    if (std::abs(core::dot(p->normal, t.normal)) < kAlike || (level == own && p->triangle >= i)) continue;
                    const core::Aabb o = all_[p->triangle].box();
                    if (box.high.x < o.low.x || o.high.x < box.low.x || box.high.y < o.low.y || o.high.y < box.low.y || box.high.z < o.low.z || o.high.z < box.low.z) continue;
                    near(p->triangle);
                }
            });
        }
    }

private:
    static constexpr std::size_t kGrain = 4096, kParts = 64;
    static constexpr float kReach = 0.8661f;            // from a cell's middle to its corner, of its size
    struct Plane {
        float away;                     // of the cell's middle
        core::Vec3 normal;
        std::uint32_t triangle;
    };
    struct In {
        std::uint64_t cell;
        Plane plane;
    };
    struct Cell {
        std::uint64_t cell;
        std::uint32_t first, count;     // in planes
    };
    struct Part {
        std::vector<Plane> planes;
        std::vector<Cell> cells;
        std::vector<std::uint32_t> slots;               // a table by the cell's number: 0, or one more than the place in `cells`
    };

    static std::uint64_t mixed(std::uint64_t cell) { return (cell ^ cell >> 31) * 0x9e3779b97f4a7c15ull; }
    static std::size_t part_of(std::uint64_t cell) { return static_cast<std::size_t>(mixed(cell) >> 58); }
    static std::size_t slot_of(std::uint64_t cell, std::size_t slots) { return static_cast<std::size_t>(mixed(cell) >> 20) & (slots - 1); }

    // Those of a level that the triangle's plane passes through beside it.
    template <class Use>
    static void each_cell(const Triangle &t, int level, const Use &use)
    {
        const double size = std::ldexp(1.0, level), part = std::ldexp(1.0, -level);
        const Point normal = exact(t.normal), corner = t.point(0);
        const core::Aabb box = t.box();
        const double reach = (std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z)) * size / 2 + kGap;
        const auto cell_of = [&](float v) { return static_cast<std::int64_t>(std::floor(double{v} * part)); };
        const auto bits = [](std::int64_t v) { return static_cast<std::uint64_t>(v + (1 << 19)) & 0xfffff; };
        for (std::int64_t x = cell_of(box.low.x); x <= cell_of(box.high.x); ++x)
            for (std::int64_t y = cell_of(box.low.y); y <= cell_of(box.high.y); ++y)
                for (std::int64_t z = cell_of(box.low.z); z <= cell_of(box.high.z); ++z) {
                    const Point middle{(static_cast<double>(x) + 0.5) * size, (static_cast<double>(y) + 0.5) * size, (static_cast<double>(z) + 0.5) * size};
                    const double away = std::abs(dot(normal, middle - corner));
                    if (away <= reach) use(static_cast<std::uint64_t>(level) << 60 | bits(x) << 40 | bits(y) << 20 | bits(z), static_cast<float>(away));
                }
    }

    const Triangles &all_;
    std::array<Part, kParts> parts_;
    unsigned levels_ = 0;               // which there are, a bit each
};

// The pairs that lie in one plane over each other, as `edge` makes them of two triangles. `key` tells pairs apart and is 0 for those that do not matter;
// of one key a few may come more than once.
template <class Key, class ToEdge>
std::vector<Edge> find_edges(const Triangles &all, core::JobPool &jobs, const Key &key, const ToEdge &edge)
{
    if (all.size() == 0) return {};
    const Cells cells(all, jobs);
    constexpr std::size_t kGrain = 2048;
    std::vector<std::vector<Edge>> found((all.size() + kGrain - 1) / kGrain);
    jobs.parallel_for(all.size(), kGrain, [&](std::size_t first, std::size_t last) {
        std::unordered_set<std::uint64_t> known;
        for (std::size_t i = first; i < last; ++i) {
            const Triangle &a = all[i];
            cells.look_round(static_cast<std::uint32_t>(i), [&](std::uint32_t n) {
                const Triangle &b = all[n];
                if (a.layer != b.layer || !(a.writes_depth || b.writes_depth)) return;
                const std::uint64_t pair = key(static_cast<std::uint32_t>(i), n);
                if (pair == 0 || known.contains(pair) || !in_one_plane(a, b)) return;
                known.insert(pair);
                found[first / kGrain].push_back(edge(static_cast<std::uint32_t>(i), n));
            });
        }
    });
    std::vector<Edge> edges;
    for (const std::vector<Edge> &f : found) edges.insert(edges.end(), f.begin(), f.end());
    return edges;
}

// Nodes 0 to count - 1 are in the order they are drawn in. Each lies higher than all it is over. Edges that go round in a circle: the first
// of it is laid down before what it should lie on, and that then goes over it.
std::vector<int> ranks_of(std::size_t count, std::vector<Edge> &edges)
{
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    std::vector<std::vector<std::uint32_t>> over(count), under(count);
    for (const auto &[low, high] : edges) over[low].push_back(high), under[high].push_back(low);
    std::vector<int> ranks(count);
    std::vector<std::size_t> waits(count);
    std::vector<bool> done(count);
    std::vector<std::uint32_t> ready;
    for (std::uint32_t n = 0; n < count; ++n)
        if (waits[n] = under[n].size(); waits[n] == 0) ready.push_back(n);
    std::uint32_t first = 0;
    for (std::size_t left = count; left > 0; --left) {
        std::uint32_t n = 0;
        if (!ready.empty()) n = ready.back(), ready.pop_back();
        else {
            while (done[first]) ++first;
            n = first;
            for (const std::uint32_t low : under[n])
                if (!done[low]) ranks[low] = std::max(ranks[low], ranks[n] + 1);
        }
        done[n] = true;
        for (const std::uint32_t high : over[n]) {
            if (done[high]) continue;
            ranks[high] = std::max(ranks[high], ranks[n] + 1);
            if (--waits[high] == 0) ready.push_back(high);
        }
    }
    return ranks;
}

// A submesh whose own triangles lie over each other becomes several, the later triangles in the later ones. How many more there are.
int split_what_lies_over_itself(const world::AssetLibrary &assets, world::Mesh &mesh, core::JobPool &jobs)
{
    Triangles triangles;
    std::vector<std::uint32_t> first_index;
    for (std::uint32_t s = 0; s < mesh.submeshes.size(); ++s) {
        const world::Submesh &submesh = mesh.submeshes[s];
        const world::Material &material = assets[submesh.material];
        if (!material.tests_depth || !material.writes_depth) continue;
        for (std::uint32_t i = submesh.first_index; i < submesh.first_index + submesh.index_count; i += 3) {
            std::array<Point, 3> points;
            for (std::uint32_t k = 0; k < 3; ++k) points[k] = placed({}, mesh.vertices[mesh.indices[i + k]].position);
            add_triangle([&](const Triangle &t) { triangles.add(t), first_index.push_back(i / 3); }, points, s, material);
        }
    }
    std::vector<Edge> edges = find_edges(
        triangles, jobs, [&](std::uint32_t a, std::uint32_t b) { return triangles[a].node == triangles[b].node ? std::uint64_t{a} << 32 | b : 0; },
        [&](std::uint32_t a, std::uint32_t b) { return Edge(std::minmax(first_index[a], first_index[b])); });
    if (edges.empty()) return 0;

    const std::vector<int> ranks = ranks_of(mesh.indices.size() / 3, edges);
    std::vector<world::Submesh> submeshes;
    std::vector<std::uint32_t> indices;
    indices.reserve(mesh.indices.size());
    for (const world::Submesh &whole : mesh.submeshes) {
        const auto begin = ranks.begin() + whole.first_index / 3, end = begin + whole.index_count / 3;
        const int highest = begin == end ? 0 : *std::max_element(begin, end);
        for (int rank = 0; rank <= highest; ++rank) {
            world::Submesh part = whole;
            part.first_index = static_cast<std::uint32_t>(indices.size());
            if (highest > 0) part.bounds = {};
            for (std::uint32_t t = whole.first_index / 3; t < (whole.first_index + whole.index_count) / 3; ++t) {
                if (ranks[t] != rank) continue;
                for (std::uint32_t k = 0; k < 3; ++k) {
                    indices.push_back(mesh.indices[t * 3 + k]);
                    if (highest > 0) part.bounds.add(mesh.vertices[indices.back()].position);
                }
            }
            part.index_count = static_cast<std::uint32_t>(indices.size()) - part.first_index;
            submeshes.push_back(part);
        }
    }
    const int more = static_cast<int>(submeshes.size() - mesh.submeshes.size());
    mesh.submeshes = std::move(submeshes);
    mesh.indices = std::move(indices);
    return more;
}

// The instances of a section in the order the game goes through them: a box's things, then its boxes from the last one on.
void add_in_the_games_order(const world::Section &section, std::vector<std::uint32_t> &to)
{
    if (section.nodes.empty()) {
        for (std::uint32_t i = 0; i < section.instance_count; ++i) to.push_back(section.first_instance + i);
        return;
    }
    std::vector<std::uint32_t> open{0};
    while (!open.empty()) {
        const world::Section::Node &node = section.nodes[open.back()];
        open.pop_back();
        to.insert(to.end(), node.instances.begin(), node.instances.end());
        open.insert(open.end(), node.nodes.begin(), node.nodes.end());
    }
}

bool everywhere(int section) { return section >= world::kFirstEverywhereSection && section < world::kFirstFarSection; }

// Which sections a view of the game can show at the same time, by their place in `sections`.
class ShownTogether {
public:
    ShownTogether(const world::TrackScene &scene, const std::vector<const world::Section *> &sections) : count_(sections.size()), together_(count_ * count_)
    {
        const auto add = [&](const auto &shows) {
            for (std::size_t a = 0; a < count_; ++a)
                for (std::size_t b = 0; b < count_; ++b)
                    if (shows(sections[a]->number) && shows(sections[b]->number)) together_[a * count_ + b] = true;
        };
        add([](int number) { return number < world::kFirstFarSection; });             // outside all zones
        for (const world::Zone &zone : scene.zones) {
            const std::unordered_set<int> listed(zone.sections.begin(), zone.sections.end());
            add([&](int number) { return everywhere(number) || listed.contains(number); });
        }
    }
    bool operator()(std::size_t a, std::size_t b) const { return together_[a * count_ + b]; }

private:
    std::size_t count_;
    std::vector<bool> together_;
};

} // namespace

DoubleSurfaces order_double_surfaces(world::TrackScene &scene, core::JobPool &jobs)
{
    const auto began = std::chrono::steady_clock::now();
    DoubleSurfaces report;
    std::vector<std::uint8_t> is_page(scene.assets.meshes.size());                      // those stay alike: a cloth goes smoothly from one to the next
    for (const world::Model &m : scene.assets.models)
        for (const world::MeshId page : m.flip_book.meshes) is_page[page.index] = 1;
    std::vector<int> split(scene.assets.meshes.size());
    jobs.parallel_for(split.size(), 1, [&](std::size_t first, std::size_t last) {
        for (std::size_t m = first; m < last; ++m)
            if (is_page[m] == 0) split[m] = split_what_lies_over_itself(scene.assets, scene.assets.meshes[m], jobs);
    });
    report.split = std::accumulate(split.begin(), split.end(), 0);

    std::vector<const world::Section *> sections;
    for (const world::Section &s : scene.sections) sections.push_back(&s);
    std::stable_sort(sections.begin(), sections.end(), [](const auto *a, const auto *b) { return std::pair(!everywhere(a->number), a->number) < std::pair(!everywhere(b->number), b->number); });

    struct Node {                       // a submesh of one of an instance's LODs
        std::uint32_t instance, lod, submesh, section;
        std::uint32_t place;            // in SurfaceRanks::ranks, counted from the instance's first
        int order;                      // Material::order
    };
    std::vector<Node> nodes;
    std::vector<std::uint32_t> instances;
    for (std::uint32_t s = 0; s < sections.size(); ++s) {
        instances.clear();
        add_in_the_games_order(*sections[s], instances);
        for (const std::uint32_t i : instances) {
            const world::Model &model = scene.assets[scene.instances[i].model];
            std::uint32_t place = 0;
            for (std::uint32_t l = 0; l < model.lods.size(); ++l) {
                const world::Mesh &mesh = scene.assets[model.lods[l].mesh];
                for (std::uint32_t k = 0; k < mesh.submeshes.size(); ++k, ++place) {
                    const world::Material &material = scene.assets[mesh.submeshes[k].material];
                    if (!model.lods[l].faces_camera && material.tests_depth && material.kind != world::MaterialClass::sky) nodes.push_back({i, l, k, s, place, material.order});
                }
            }
        }
    }
    std::stable_sort(nodes.begin(), nodes.end(), [](const Node &a, const Node &b) { return a.order < b.order; });

    constexpr std::size_t kGrain = 256;
    std::vector<std::vector<Triangle>> pieces((nodes.size() + kGrain - 1) / kGrain);
    jobs.parallel_for(nodes.size(), kGrain, [&](std::size_t first, std::size_t last) {
        for (std::size_t n = first; n < last; ++n) {
            const world::Instance &instance = scene.instances[nodes[n].instance];
            const world::Mesh &mesh = scene.assets[scene.assets[instance.model].lods[nodes[n].lod].mesh];
            const world::Submesh &submesh = mesh.submeshes[nodes[n].submesh];
            for (std::uint32_t i = submesh.first_index; i < submesh.first_index + submesh.index_count; i += 3) {
                std::array<Point, 3> points;
                for (std::uint32_t k = 0; k < 3; ++k) points[k] = placed(instance.current, mesh.vertices[mesh.indices[i + k]].position);
                add_triangle([&](const Triangle &t) { pieces[n / kGrain].push_back(t); }, points, static_cast<std::uint32_t>(n), scene.assets[submesh.material]);
            }
        }
    });
    Triangles triangles;
    for (std::vector<Triangle> &p : pieces) {
        for (const Triangle &t : p) triangles.add(t);
        p = {};
    }

    const ShownTogether by_the_game(scene, sections);
    const auto copy = [&](const Node &n) { return n.instance < scene.only_for_zones.size() && scene.only_for_zones[n.instance] != 0; };
    std::vector<Edge> edges = find_edges(
        triangles, jobs,
        [&](std::uint32_t ta, std::uint32_t tb) -> std::uint64_t {
            const std::uint32_t na = triangles[ta].node, nb = triangles[tb].node;
            const Node &a = nodes[na], &b = nodes[nb];
            if (na == nb || (a.instance == b.instance ? a.lod != b.lod : !by_the_game(a.section, b.section) && (copy(a) || copy(b)))) return 0;
            return std::uint64_t{std::min(na, nb)} << 32 | std::max(na, nb);            // the higher one is not 0
        },
        [&](std::uint32_t ta, std::uint32_t tb) {
            Edge edge = std::minmax(triangles[ta].node, triangles[tb].node);
            const auto far = [&](std::uint32_t n) { return sections[nodes[n].section]->number >= world::kFirstFarSection; };
            if (!by_the_game(nodes[edge.first].section, nodes[edge.second].section) && far(edge.second) && !far(edge.first)) std::swap(edge.first, edge.second);
            return edge;
        });
    const std::vector<int> ranks = ranks_of(nodes.size(), edges);
    scene.ranks.first.assign(scene.instances.size(), world::kNone);
    scene.ranks.ranks.clear();
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        if (ranks[n] == 0) continue;
        std::uint32_t &first = scene.ranks.first[nodes[n].instance];
        if (first == world::kNone) {
            first = static_cast<std::uint32_t>(scene.ranks.ranks.size());
            std::size_t all = 0;
            for (const world::ModelLod &l : scene.assets[scene.instances[nodes[n].instance].model].lods) all += scene.assets[l.mesh].submeshes.size();
            scene.ranks.ranks.resize(first + all);
        }
        scene.ranks.ranks[first + nodes[n].place] = static_cast<std::uint8_t>(std::min(ranks[n], world::kHighestRank));
        ++report.raised;
        report.highest = std::max(report.highest, ranks[n]);
    }
    report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    return report;
}

} // namespace disc
