#include "import/world/track_path.h"

#include <limits>

namespace disc {
namespace {

constexpr std::uint32_t kLines = 0x34148, kPoints = 0x34149;
constexpr std::size_t kLineBytes = 40, kPointBytes = 20;
constexpr int kSteps = 64;                              // between two points, when looking for the nearest place

} // namespace

core::Result<TrackPath> TrackPath::read(const ChunkIndex &file)
{
    const Chunk *lines = file.first(kLines), *points = file.first(kPoints);
    if (!lines || !points) return core::Error{"no path round the track"};
    TrackPath path;
    Record l(lines->body), p(points->body);
    for (std::size_t at = 0; at + kLineBytes <= l.size(); at += kLineBytes) {
        Line line;
        line.closed = l.u8(at + 1) != 0;
        for (int i = l.s16(at + 2); i < l.s16(at + 4); ++i) {
            const std::size_t point = static_cast<std::size_t>(i) * kPointBytes;
            line.points.push_back({p.f32(point), p.f32(point + 4)});
        }
        if (line.points.size() < 2 || !p.good()) return core::Error{"the path round the track is broken"};
        path.lines_.push_back(std::move(line));
    }
    if (path.lines_.empty()) return core::Error{"the path round the track is empty"};
    return path;
}

core::Vec2 TrackPath::Line::control(int i) const
{
    const int count = static_cast<int>(points.size());
    auto get = [&](int k) { return points[static_cast<std::size_t>(k)]; };
    if (closed) return get((i % count + count) % count);
    if (i < 0) return get(0) * 2.0f - get(1);
    if (i >= count) return get(count - 1) * 2.0f - get(count - 2);
    return get(i);
}

core::Vec2 TrackPath::Line::point(int from, float t) const
{
    const core::Vec2 a = control(from - 1), b = control(from), c = control(from + 1), d = control(from + 2);
    return b + ((c - a) * t + (a * 2.0f - b * 5.0f + c * 4.0f - d) * (t * t) + (b * 3.0f - a - c * 3.0f + d) * (t * t * t)) * 0.5f;
}

core::Vec2 TrackPath::Line::slope(int from, float t) const
{
    const core::Vec2 a = control(from - 1), b = control(from), c = control(from + 1), d = control(from + 2);
    return ((c - a) + (a * 2.0f - b * 5.0f + c * 4.0f - d) * (2 * t) + (b * 3.0f - a - c * 3.0f + d) * (3 * t * t)) * 0.5f;
}

core::Vec2 TrackPath::ahead_at(core::Vec2 place) const
{
    float nearest = std::numeric_limits<float>::max();
    core::Vec2 ahead{1, 0};
    for (const Line &line : lines_) {
        const int count = static_cast<int>(line.points.size());
        for (int i = 0; i < (line.closed ? count : count - 1); ++i)
            for (int step = 0; step <= kSteps; ++step) {
                const float t = static_cast<float>(step) / kSteps;
                const float away = core::length(line.point(i, t) - place);
                if (away >= nearest) continue;
                nearest = away;
                ahead = line.slope(i, t);
            }
    }
    const float l = core::length(ahead);
    return l > 0 ? ahead * (1 / l) : core::Vec2{1, 0};
}

} // namespace disc
