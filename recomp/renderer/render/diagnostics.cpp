#include "render/diagnostics.h"

namespace render {
Diagnostics &diagnostics()
{
    static Diagnostics d;
    return d;
}

std::vector<ShaderCost> &shader_costs()
{
    static std::vector<ShaderCost> costs;
    return costs;
}

} // namespace render
