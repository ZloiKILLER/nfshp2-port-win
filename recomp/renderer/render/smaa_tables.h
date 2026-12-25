// The two pictures SMAA looks things up in (shaders/smaa/, licence there): what an edge's shape means, and how far to the next crossing.
#pragma once
#include <memory>

#include "render/card/card.h"

namespace render {

struct SmaaTables {
    std::shared_ptr<Image> area, search;
};
core::Result<SmaaTables> load_smaa_tables(Card &card);

} // namespace render
