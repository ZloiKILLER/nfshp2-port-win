// The 48 bytes before every recorded part of the music and speech files.
#pragma once
#include <cstddef>
#include <optional>

#include "core/files.h"

namespace disc {

inline constexpr std::size_t kPartHeaderBytes = 48;

struct PartHeader {
    std::size_t bytes = 0;              // of sound, all channels
    int rate = 0;                       // Hz
};

std::optional<PartHeader> read_part_header(core::FileReader &file, std::size_t at);     // none: there is no such header there

} // namespace disc
