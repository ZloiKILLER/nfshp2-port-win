#include "import/common/own_level.h"

#include <algorithm>
#include <cmath>

#include "core/math.h"

namespace disc {

// The game's sum, eSolid::CalcAutoK: a part that lies flat is mostly seen along it, so its picture counts as finer.
world::LevelRule level_rule(float density, std::int16_t facing_z, std::uint16_t facing_angle, const PictureMeasure &picture)
{
    if (!(density > 0) || picture.width <= 0 || picture.height <= 0) return {world::LevelRule::kUnsaid};
    const float z = static_cast<float>(facing_z) / 16384, upright = std::sqrt(std::max(0.0f, 1 - z * z));
    const float turned = std::max(0.0f, std::cos(static_cast<float>(facing_angle) * (2 * core::kPi / 65536)));
    const float part = 0.8f * (turned * 0.4f + 0.6f), seen = std::max(0.001f, part * upright + 1 - part);
    const float texels = 0.5f * std::log2(static_cast<float>(picture.width) * static_cast<float>(picture.height));
    const float steep = picture.steepness > 0 ? 2.0f : 1.0f;
    const int sixteenths = static_cast<int>(((0.5f * std::log2(density / seen) + texels) * steep + static_cast<float>(picture.level_words) / 16) * 16);
    // The game keeps the number in a byte with no sign: less than nothing is a large one there, and the smallest level is shown from close by
    // on. So mountains on the horizon and shadows on the ground look as they do.
    if (sixteenths < 0) return {world::LevelRule::kSmallest};
    return {static_cast<float>(sixteenths % 256) / 16 - texels, steep};
}

} // namespace disc
