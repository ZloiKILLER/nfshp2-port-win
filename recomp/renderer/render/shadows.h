// The shadows of cars and whatever else casts one: each seen from its light into a cell of one map, then laid over the picture within a
// box of its own (shaders/shadow_cast.*, shadow_box.*). An object in a tunnel has a cell for each of its lamps too, and one box for
// what they lose to it (shadow_lamps.*).
#pragma once
#include <memory>
#include <vector>

#include "render/card/frame.h"
#include "render/gather.h"
#include "render/settings.h"
#include "render/step.h"
#include "render/view_math.h"

namespace render {

class Shadows {
public:
    Shadows(Memory &memory, bool merges_draws) : memory_(memory), merges_draws_(merges_draws) {}

    core::Result<bool> cast(DrawnFrame &frame, Commands &commands, const Step &step, float fraction, double seconds, Quality quality, float softness);
    // Instead of cast(): those of the cars' side mirrors, for what their paint reads by pair_records() and map().
    core::Result<bool> cast_side_mirrors(DrawnFrame &frame, Commands &commands, const Step &step, float fraction, double seconds, float softness);
    std::vector<SideMirrorPair> pair_records(const Step &step) const;                       // by pair, the first of nobody
    Image *map() const { return cells_.empty() ? nullptr : map_.get(); }
    void clear() { cells_.clear(); }
    bool any() const { return !cells_.empty(); }
    // Inside a pass whose depth is only read; `depth` is that picture. shown: how high the view is shown, 1: as a player's; here: the view,
    // by only_in().
    void lay(DrawnFrame &frame, Commands &commands, const ViewMath &view, Image &depth, float shown, std::uint8_t here) const;

private:
    struct Cell {
        const ShadowPlan *plan = nullptr;
        int lamp = -1;                                  // of Shadow::lamps; -1: its main light
        std::uint32_t x = 0, y = 0, size = 0;           // in the map
        // Places are told from the object's middle, which the light may be miles away from: the axis goes from the light through it.
        Vec3 middle, s, t, axis;                        // the cell's axes in the world
        float away = 0;                                 // from the light to the middle
        float spread = 0;                               // tangent of the cell's half angle
        float object_spread = 0;                        // of the object's own
        float start = 0, depth = 0;                     // where the object begins on the axis (below 0), and how deep it is
    };
    core::Result<bool> draw(DrawnFrame &frame, Commands &commands, const Step &step, double seconds, std::uint32_t largest);     // the cells
    static bool aim(const ShadowPlan &plan, Vec3 light, float fraction, Cell &cell);
    void lay_lamps(DrawnFrame &frame, Commands &commands, const ViewMath &view, Image &depth, float shown, std::uint8_t here) const;
    void place(std::uint32_t largest, std::uint32_t map_size);

    Memory &memory_;
    bool merges_draws_;                 // CardTraits
    std::shared_ptr<Buffer> merged_;    // the triangles of all that casts, then
    std::shared_ptr<Image> map_;
    std::vector<Cell> cells_;
    float fraction_ = 1;
    float softness_ = 1;                // of the edges, times
    bool half_reads_ = false;           // of the map, for the soft edge
};

} // namespace render
