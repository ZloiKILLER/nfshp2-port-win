// Not written yet.
#include "import/interface.h"

#include <format>

namespace disc {

core::Result<InterfaceAssets> load_interface(Loading &, std::string_view file)
{
    return core::Error{std::format("{}: the importer is not written yet", file)};
}

} // namespace disc
