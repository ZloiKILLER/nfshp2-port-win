#include "import/car/same_place.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <tuple>

namespace disc {
namespace {

using core::Vec2;
using core::Vec3;

constexpr float kFlat = 0.0005f;        // corners closer than this to another triangle's plane lie in it
constexpr float kSame = 0.0001f;        // corners closer than this to each other are one
constexpr float kLeastArea = 1e-5f;     // square metres: smaller overlaps are edges that touch
constexpr float kSunk = 0.001f;
constexpr float kSamePicture = 0.02f;   // of a picture's width: two surfaces that show the same this closely look the same
constexpr int kPasses = 6;
constexpr float kNextStep = 0.7f;       // times the one before: layers a coat apart on the disc would only meet the next one again

struct Face {
    std::array<Vec3, 3> at;
    std::array<Vec2, 3> uv;
    Vec3 normal;
    float low = 0, high = 0;            // along x
    std::size_t part = 0, first = 0;    // where its three indices are
};

std::vector<Face> faces_of(const Solid &solid)
{
    std::vector<Face> faces;
    for (std::size_t p = 0; p < solid.parts.size(); ++p) {
        const Part &part = solid.parts[p];
        for (std::size_t i = 0; i + 2 < part.triangles.size(); i += 3) {
            Face f;
            for (std::size_t c = 0; c < 3; ++c) {
                const PartVertex &v = part.vertices[part.triangles[i + c]];
                f.at[c] = v.position;
                f.uv[c] = v.uv;
            }
            const Vec3 n = core::cross(f.at[1] - f.at[0], f.at[2] - f.at[0]);
            if (core::length(n) < 1e-9f) continue;
            f.normal = core::normalize(n);
            f.low = std::min({f.at[0].x, f.at[1].x, f.at[2].x});
            f.high = std::max({f.at[0].x, f.at[1].x, f.at[2].x});
            f.part = p;
            f.first = i;
            faces.push_back(f);
        }
    }
    return faces;
}

bool same_corners(const Face &a, const Face &b)
{
    return std::all_of(a.at.begin(), a.at.end(), [&](Vec3 p) {
        return std::any_of(b.at.begin(), b.at.end(), [&](Vec3 q) { return core::length(p - q) < kSame; });
    });
}

float turn(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }

// The area b covers of a, both laid into a's plane.
float overlap(const Face &a, const Face &b)
{
    const Vec3 u = core::normalize(a.at[1] - a.at[0]), v = core::cross(a.normal, u);
    auto flat = [&](Vec3 p) { return Vec2{core::dot(p - a.at[0], u), core::dot(p - a.at[0], v)}; };
    const std::array<Vec2, 3> edge{flat(a.at[0]), flat(a.at[1]), flat(a.at[2])};
    std::vector<Vec2> shape{flat(b.at[0]), flat(b.at[1]), flat(b.at[2])}, cut;
    for (std::size_t e = 0; e < 3 && !shape.empty(); ++e) {
        const Vec2 from = edge[e], along = edge[(e + 1) % 3] - from;
        cut.clear();
        for (std::size_t i = 0; i < shape.size(); ++i) {
            const Vec2 p = shape[i], q = shape[(i + 1) % shape.size()];
            const float in_p = turn(along, p - from), in_q = turn(along, q - from);
            if (in_p >= 0) cut.push_back(p);
            if ((in_p >= 0) != (in_q >= 0)) cut.push_back(core::lerp(p, q, in_p / (in_p - in_q)));
        }
        shape.swap(cut);
    }
    float area = 0;
    for (std::size_t i = 0; i < shape.size(); ++i) area += turn(shape[i], shape[(i + 1) % shape.size()]);
    return std::abs(area) * 0.5f;
}

bool in_one_place(const Face &a, const Face &b)
{
    if (std::abs(core::dot(a.normal, b.normal)) < 0.999f) return false;
    for (Vec3 p : b.at)
        if (std::abs(core::dot(p - a.at[0], a.normal)) > kFlat) return false;
    return overlap(a, b) > kLeastArea;
}

// Both show the same piece of the same picture wherever they meet: which of them wins cannot be seen.
bool looks_the_same(const Face &a, const Face &b, const Solid &solid)
{
    const Part &pa = solid.parts[a.part], &pb = solid.parts[b.part];
    if (pa.picture != pb.picture || pa.light_material != pb.light_material || pa.lit != pb.lit || pa.reflects != pb.reflects) return false;
    const Vec3 u = a.at[1] - a.at[0], v = a.at[2] - a.at[0], n = core::cross(u, v);
    const float k = 1.0f / core::dot(n, n);
    for (std::size_t c = 0; c < 3; ++c) {
        const Vec3 p = b.at[c] - a.at[0];
        const float s = core::dot(core::cross(p, v), n) * k, t = core::dot(core::cross(u, p), n) * k;
        const Vec2 uv = a.uv[0] + (a.uv[1] - a.uv[0]) * s + (a.uv[2] - a.uv[0]) * t;
        if (core::length(uv - b.uv[c]) > kSamePicture) return false;
    }
    return true;
}

// f(earlier, later) in the file's order for all that lie in one another.
template <class F>
void each_pair(const std::vector<Face> &faces, F f)
{
    std::vector<std::size_t> by_x(faces.size());
    for (std::size_t i = 0; i < by_x.size(); ++i) by_x[i] = i;
    std::sort(by_x.begin(), by_x.end(), [&](std::size_t a, std::size_t b) { return std::tie(faces[a].low, a) < std::tie(faces[b].low, b); });
    for (std::size_t i = 0; i < by_x.size(); ++i)
        for (std::size_t j = i + 1; j < by_x.size() && faces[by_x[j]].low <= faces[by_x[i]].high; ++j) {
            const std::size_t first = std::min(by_x[i], by_x[j]), second = std::max(by_x[i], by_x[j]);
            if (in_one_place(faces[first], faces[second])) f(first, second);
        }
}

int leave_out(Solid &solid, const std::vector<Face> &faces, const std::vector<bool> &out)
{
    int count = 0;
    for (std::size_t i = faces.size(); i-- > 0;) {      // from the last one: the places of those before stay
        if (!out[i]) continue;
        auto &triangles = solid.parts[faces[i].part].triangles;
        const auto at = triangles.begin() + static_cast<std::ptrdiff_t>(faces[i].first);
        triangles.erase(at, at + 3);
        ++count;
    }
    return count;
}

struct Place {                          // a position as a key
    float x, y, z;
    explicit Place(Vec3 p) : x(p.x), y(p.y), z(p.z) {}
    friend bool operator<(const Place &a, const Place &b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); }
};

// Glass goes up with all glass that touches it, so that no gap opens; an opaque triangle alone, or with those that share its vertices.
void raise(Solid &solid, const std::vector<Face> &faces, const std::vector<bool> &upper, const std::vector<bool> &clear, bool keep_vertices, float by)
{
    std::map<Place, Vec3> glass;
    for (std::size_t p = 0, i = 0; p < solid.parts.size(); ++p) {
        Part &part = solid.parts[p];
        std::vector<bool> moved(part.vertices.size());
        for (; i < faces.size() && faces[i].part == p; ++i) {
            if (!upper[i]) continue;
            for (std::size_t c = 0; c < 3; ++c) {
                std::uint32_t &v = part.triangles[faces[i].first + c];
                if (clear[p]) {
                    glass.emplace(Place(part.vertices[v].position), faces[i].normal * by);
                    continue;
                }
                if (!keep_vertices) {
                    part.vertices.push_back(PartVertex(part.vertices[v]));
                    v = static_cast<std::uint32_t>(part.vertices.size() - 1);
                    moved.push_back(false);
                }
                if (!moved[v]) part.vertices[v].position += faces[i].normal * by;
                moved[v] = true;
            }
        }
    }
    for (std::size_t p = 0; p < solid.parts.size() && !glass.empty(); ++p)
        if (clear[p])
            for (PartVertex &v : solid.parts[p].vertices)
                if (const auto at = glass.find(Place(v.position)); at != glass.end()) v.position += at->second;
}

// How far along `up` the body lies from p, if it does within `reach` to either side: above 0, p is over the body.
bool height_over(const std::vector<Face> &body, Vec3 p, Vec3 up, float reach, float &height)
{
    bool found = false;
    for (const Face &f : body) {
        const float slope = core::dot(f.normal, up);
        if (std::abs(slope) < 0.2f || f.low > p.x + reach || f.high < p.x - reach) continue;
        const float t = core::dot(p - f.at[0], f.normal) / slope;
        if (std::abs(t) > reach || (found && std::abs(t) >= std::abs(height))) continue;
        const Vec3 foot = p - up * t;
        bool inside = true;
        for (std::size_t e = 0; e < 3 && inside; ++e) {
            const Vec3 along = f.at[(e + 1) % 3] - f.at[e];
            inside = core::dot(core::cross(along, foot - f.at[e]), f.normal) >= -kSame * core::length(along);
        }
        if (inside) height = t, found = true;
    }
    return found;
}

} // namespace

SamePlace settle_same_places(Solid &solid, const IsSeeThrough &see_through, bool keep_vertices)
{
    SamePlace result;
    std::vector<Face> faces = faces_of(solid);
    std::vector<bool> clear(solid.parts.size());
    for (std::size_t p = 0; p < clear.size(); ++p) clear[p] = see_through(solid.parts[p]);

    std::vector<bool> out(faces.size());
    each_pair(faces, [&](std::size_t first, std::size_t second) {
        if (!clear[faces[first].part] && !clear[faces[second].part] && same_corners(faces[first], faces[second])) out[first] = true;
    });
    result.left_out = leave_out(solid, faces, out);

    for (int pass = 0; pass <= kPasses; ++pass) {
        faces = faces_of(solid);
        std::vector<bool> upper(faces.size());
        int pairs = 0;
        each_pair(faces, [&](std::size_t first, std::size_t second) {
            const bool first_clear = clear[faces[first].part], second_clear = clear[faces[second].part];
            if (first_clear && second_clear) return;    // neither hides the other: both are seen
            if (!first_clear && !second_clear && looks_the_same(faces[first], faces[second], solid)) return;
            ++pairs;
            upper[first_clear ? first : second] = true;
        });
        result.still = pairs;
        if (pairs == 0 || pass == kPasses) break;
        if (pass == 0) result.raised = static_cast<int>(std::count(upper.begin(), upper.end(), true));
        raise(solid, faces, upper, clear, keep_vertices, kCoat * std::pow(kNextStep, static_cast<float>(pass)));
    }
    return result;
}

int raise_marks(Solid &marks, const Solid &body)
{
    const std::vector<Face> faces = faces_of(body), own = faces_of(marks);
    std::map<Place, Vec3> up;                           // vertices in one place move together, or the marks would tear
    for (const Face &f : own)
        for (Vec3 p : f.at) up[Place(p)] += f.normal;
    std::map<Place, float> by;
    for (const auto &[place, normal] : up) {
        const Vec3 p{place.x, place.y, place.z};
        float height = 0;
        if (height_over(faces, p, core::normalize(normal), kCoat, height) && height > -kSunk && height < kCoat) by[place] = kCoat - height;
    }
    int raised = 0;
    for (Part &part : marks.parts)
        for (PartVertex &v : part.vertices)
            if (const auto at = by.find(Place(v.position)); at != by.end()) {
                v.position += core::normalize(up[at->first]) * at->second;
                ++raised;
            }
    return raised;
}

std::vector<MarkCorner> marks_on_body(const Solid &marks, const Solid &body)
{
    auto first_vertices = [](const Solid &s) {
        std::vector<std::uint32_t> first;
        std::uint32_t count = 0;
        for (const Part &part : s.parts) first.push_back(count), count += static_cast<std::uint32_t>(part.vertices.size());
        return first;
    };
    const std::vector<std::uint32_t> body_first = first_vertices(body), marks_first = first_vertices(marks);
    const std::vector<Face> faces = faces_of(body);
    std::vector<MarkCorner> corners;
    for (const Face &mark : faces_of(marks)) {
        const auto under = std::find_if(faces.begin(), faces.end(), [&](const Face &f) {
            return std::abs(f.low - mark.low) < kSame && core::dot(f.normal, mark.normal) > 0.99f && same_corners(mark, f);
        });
        if (under == faces.end()) continue;
        const Part &on = body.parts[under->part], &part = marks.parts[mark.part];
        for (std::size_t c = 0; c < 3; ++c) {
            const std::uint32_t v = part.triangles[mark.first + c];
            for (std::size_t b = 0; b < 3; ++b)
                if (core::length(under->at[b] - mark.at[c]) < kSame) {
                    corners.push_back({body_first[under->part] + on.triangles[under->first + b], marks_first[mark.part] + v, part.vertices[v].uv});
                    break;
                }
        }
    }
    return corners;
}

} // namespace disc
