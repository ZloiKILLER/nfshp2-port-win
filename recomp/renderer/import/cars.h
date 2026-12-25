// Cars of the disc.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "core/result.h"
#include "import/loading.h"
#include "world/car.h"

namespace disc {

std::vector<std::string> list_cars(const core::FileTree &data);        // by the names of their folders

core::Result<world::CarModel> load_car(Loading &loading, std::string_view name);

} // namespace disc
