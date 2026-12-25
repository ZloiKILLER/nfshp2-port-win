// Movies of the disc, read while they play.
#pragma once
#include <memory>
#include <string_view>

#include "core/files.h"
#include "core/result.h"
#include "world/streams.h"

namespace disc {

core::Result<std::unique_ptr<world::MovieStream>> open_movie(const core::FileTree &data, std::string_view name);

} // namespace disc
