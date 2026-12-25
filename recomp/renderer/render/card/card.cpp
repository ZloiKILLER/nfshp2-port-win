#include "render/card/card.h"

#include <algorithm>
#include <cctype>

namespace render {

bool called_like(const std::string &name, const std::string &part)
{
    auto small = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
    return !std::ranges::search(name, part, {}, small, small).empty() || part.empty();
}

} // namespace render
