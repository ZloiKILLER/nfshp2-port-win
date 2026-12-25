#include "import/sound/engine_curves.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <string_view>

#include "core/bytes.h"

namespace disc {
namespace {

// A table file: which loop each of its eight slots is for, and where the slot's curve lies, counted from its own field.
constexpr std::size_t kSlots = 8, kSlotLoops = 0x20, kSlotCurves = 0x128;
constexpr float kLoudest = 127;

core::Result<int> read_table(std::span<const std::byte> file, std::string_view name, EngineCurves &curves)
{
    if (file.size() < kSlotCurves + 4 * kSlots || std::memcmp(file.data(), "CRDl", 4) != 0)
        return core::Error{std::format("{}: not an engine table", name)};
    int read = 0;
    for (std::size_t slot = 0; slot < kSlots; ++slot) {
        const int loop = *core::read_at<std::int8_t>(file, kSlotLoops + slot);
        const std::size_t field = kSlotCurves + 4 * slot, offset = *core::read_at<std::uint32_t>(file, field);
        if (loop < 0 || offset == 0) continue;
        if (static_cast<std::size_t>(loop) >= kEngineLoops.size() || field + offset + EngineCurves::kPoints > file.size())
            return core::Error{std::format("{}: slot {} leads nowhere", name, slot)};
        for (std::size_t i = 0; i < EngineCurves::kPoints; ++i) {
            const auto level = *core::read_at<std::int8_t>(file, field + offset + i);
            curves.volume[static_cast<std::size_t>(loop)][i] = std::max(0.0f, static_cast<float>(level) / kLoudest);
        }
        ++read;
    }
    return read;
}

} // namespace

float EngineCurves::at(std::size_t loop, float of_highest) const
{
    const float place = std::clamp(of_highest, 0.0f, 1.0f) * static_cast<float>(kPoints - 1);
    const std::size_t i = std::min(static_cast<std::size_t>(place), kPoints - 2);
    const float part = place - static_cast<float>(i);
    return volume[loop][i] * (1 - part) + volume[loop][i + 1] * part;
}

core::Result<EngineCurves> load_engine_curves(Loading &loading)
{
    EngineCurves curves;
    int loops = 0;
    for (const std::string_view name : {"SOUND/ENGINE.LTB", "SOUND/ENGINE.CTB"}) {          // load, coast
        const auto file = loading.file(name);
        if (!file) return core::Error{file.error()};
        const auto read = read_table(**file, name, curves);
        if (!read) return core::Error{read.error()};
        loops += *read;
        loading.drop(name);
    }
    if (loops != static_cast<int>(kEngineLoops.size())) return core::Error{std::format("the engine tables are for {} loops", loops)};
    return curves;
}

} // namespace disc
