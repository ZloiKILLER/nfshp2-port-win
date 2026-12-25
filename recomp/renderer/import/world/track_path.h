// The line round the track the game measures progress by. Here it only says which way a car faces on the grid.
#pragma once
#include <vector>

#include "core/math.h"
#include "core/result.h"
#include "import/world/chunk_index.h"

namespace disc {

class TrackPath {
public:
    static core::Result<TrackPath> read(const ChunkIndex &file);

    // The way ahead, length 1, at the place of the path nearest to `place`, as driven forward.
    core::Vec2 ahead_at(core::Vec2 place) const;

private:
    struct Line {
        bool closed = false;
        std::vector<core::Vec2> points;
        core::Vec2 control(int i) const;                // past the ends too
        core::Vec2 point(int from, float t) const;      // a smooth curve through the points
        core::Vec2 slope(int from, float t) const;
    };
    std::vector<Line> lines_;
};

} // namespace disc
