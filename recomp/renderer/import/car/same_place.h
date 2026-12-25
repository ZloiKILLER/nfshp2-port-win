// Surfaces that lie in the place of others. The game drew them one after the other and let the later one win where the depths came out
// equal, or nearly. Here every such place is settled while loading, so that nothing has to be drawn with its depth pushed about:
//   the same triangle twice           the one that lost is left out
//   one over a part of another        the upper one is raised by the thickness of a coat of paint
//   the marks of a dented car         the same, and in CarExtras as a second picture of the body's own triangles
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "import/common/solid_file.h"

namespace disc {

inline constexpr float kCoat = 0.002f;                  // metres. Most cars' marks lie higher than this over the body as they are

using IsSeeThrough = std::function<bool(const Part &)>;

struct SamePlace {
    int left_out = 0;                   // triangles
    int raised = 0;
    int still = 0;                      // pairs that lie in one another after all
};
// `keep_vertices`: none may be added, damage keys count them. Else a raised triangle gets its own where the one below shares them.
SamePlace settle_same_places(Solid &solid, const IsSeeThrough &see_through, bool keep_vertices);

// The marks of a dented car, raised where they lie in the body or less than a coat above it. Returns how many vertices were.
int raise_marks(Solid &marks, const Solid &body);

struct MarkCorner {
    std::uint32_t body_vertex = 0;      // counted through the file's body, as damage keys count
    std::uint32_t mark_vertex = 0;      // and through its marks
    core::Vec2 uv;                      // of the marks' picture
};
// For the marks that are the body's own triangles: three corners for each. Call it with both as they are in the file.
std::vector<MarkCorner> marks_on_body(const Solid &marks, const Solid &body);

} // namespace disc
