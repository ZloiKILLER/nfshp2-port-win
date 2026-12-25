#include "render/quads.h"

#include <algorithm>
#include <cmath>

namespace render {

void draw_quads(const PictureContext &c, const PlannedQuads &planned, Pipe pipe, const Rect &place, Extent to)
{
    const std::vector<PlannedQuad> &quads = planned.quads;
    const Vec2 size = place.high - place.low;
    if (quads.empty() || size.x <= 0 || size.y <= 0) return;
    std::vector<QuadVertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.reserve(quads.size() * 4);
    indices.reserve(quads.size() * 6);
    for (const PlannedQuad &q : quads) {
        const std::uint32_t first = static_cast<std::uint32_t>(vertices.size());
        for (std::size_t i = 0; i < 4; ++i) {
            const QuadCorner &a = q.previous[i], &b = q.current[i];
            const Vec2 uv = core::lerp(a.uv, b.uv, c.fraction), at = core::lerp(a.position, b.position, c.fraction);
            const Vec2 from = at - q.mask_place.low, whole = q.mask_place.high - q.mask_place.low;
            vertices.push_back({at, {uv.x, uv.y, core::lerp(a.q, b.q, c.fraction)}, core::lerp(a.colour, b.colour, c.fraction), q.texture, (q.covers ? 1u : 0u) | (q.past_whole ? 2u : 0u) | std::uint32_t{q.cut} << 8, q.cell,
                                q.mask == kNoMask ? Vec2{} : Vec2{from.x / whole.x, from.y / whole.y}, q.mask});
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 2u, 1u, 3u}) indices.push_back(first + i);
    }
    const Slice v = c.frame.memory.put(std::span<const QuadVertex>(vertices)), n = c.frame.memory.put(std::span<const std::uint32_t>(indices));
    if (!v.buffer || !n.buffer) return;

    c.commands.bind(pipe);
    const Vec4 push{2 / size.x, 2 / size.y, 1 + 2 * place.low.x / size.x, 1 + 2 * place.low.y / size.y};
    c.commands.constants(push);
    c.commands.vertices(v.place());
    c.commands.indices(n.place(), true);
    const float w = static_cast<float>(to.width), h = static_cast<float>(to.height);
    c.commands.view(to);
    const bool in_view = pipe == Pipe::quad_behind || pipe == Pipe::quad_round;
    if (in_view) {
        c.commands.depth(pipe == Pipe::quad_behind, false);
        c.commands.stencil(pipe == Pipe::quad_round, 0);
    }
    constexpr Pipe kLays[] = {Pipe::quad, Pipe::quad_take, Pipe::quad_turn, Pipe::quad_least};
    PlannedQuad::Lay lay = PlannedQuad::Lay::over;
    std::uint32_t window = 0;
    c.commands.bind(planned.windows[window]);
    for (std::size_t first = 0; first < quads.size();) {
        std::size_t last = first;
        while (last < quads.size() && quads[last].clip == quads[first].clip && quads[last].lay == quads[first].lay && quads[last].window == quads[first].window) ++last;
        const Rect &r = c.step.clips[quads[first].clip];
        auto across = [&](float x) { return static_cast<std::int32_t>(std::lround(std::clamp((x - place.low.x) * w / size.x, 0.0f, w))); };
        auto down = [&](float y) { return static_cast<std::int32_t>(std::lround(std::clamp((y - place.low.y) * h / size.y, 0.0f, h))); };
        const std::int32_t x0 = across(r.low.x), y0 = down(r.low.y), x1 = across(r.high.x), y1 = down(r.high.y);
        if (x1 > x0 && y1 > y0) {
            if (pipe == Pipe::quad && quads[first].lay != lay) c.commands.bind(kLays[static_cast<std::size_t>(lay = quads[first].lay)]);
            if (quads[first].window != window) c.commands.bind(planned.windows[window = quads[first].window]);
            c.commands.clip(x0, y0, static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0));
            c.commands.draw_indexed(static_cast<std::uint32_t>((last - first) * 6), static_cast<std::uint32_t>(first * 6));
        }
        first = last;
    }
    if (in_view) c.commands.clip(0, 0, to.width, to.height);        // the view goes on after them
}

} // namespace render
