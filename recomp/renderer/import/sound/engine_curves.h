// How loud each of the twelve loops of a car's engine is over the engine's speed.
#pragma once
#include <array>
#include <cstddef>

#include "core/result.h"
#include "import/loading.h"

namespace disc {

// The loops in the order the cars list them: load then coast; of each the engine's low, middle and high, then the exhaust's.
inline constexpr std::array<const char *, 12> kEngineLoops = {"lelo", "lemd", "lehi", "lxlo", "lxmd", "lxhi",
                                                              "ceid", "cemd", "cehi", "cxid", "cxmd", "cxhi"};

struct EngineCurves {
    static constexpr std::size_t kPoints = 441;         // from standing still to the car's highest engine speed, evenly
    std::array<std::array<float, kPoints>, kEngineLoops.size()> volume = {};               // 0..1

    float at(std::size_t loop, float of_highest) const;  // the volume at a part (0..1) of the highest engine speed
};

core::Result<EngineCurves> load_engine_curves(Loading &loading);

} // namespace disc
