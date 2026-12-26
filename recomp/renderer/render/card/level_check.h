// Which level of a picture a card shows where its anisotropic filter reads it. Between two levels a card may go over to the smaller one
// earlier than asked, to save time: then thin things far off (the bars of a fence, leaves) are gone too soon. No card says so, and it
// changes with the driver and its settings, so it is measured when the renderer starts and whenever the player chooses another filter.
#pragma once
#include <memory>

#include "core/result.h"
#include "render/card/frame.h"
#include "render/card/texture_table.h"
#include "render/pipes.h"

namespace render {

class Card;

struct LevelShift {                     // how many levels too small, all distances taken together; below 0: too large
    float straight = 0;                 // of a surface seen from the front
    float slanted = 0;                  // of one seen from the side
    // What to add to a picture's level: it brings back the detail both lack and nothing more, so nothing comes to flicker. A card that
    // shows more detail than asked is left alone: its owner may have told the driver to.
    float correction() const;
};

// Of a picture read the way of `kind`. The card must be idle, its pipes made for `formats`.
core::Result<LevelShift> measure_levels(Card &card, std::shared_ptr<BufferPool> buffers, const PictureFormats &formats, const SamplerKind &kind = {.of_world = true});

// The filter the player wants, with the corrections this card needs for it and for the flat pictures. The card must be idle, its pipes made for `formats`.
void choose_filter(Card &card, std::shared_ptr<BufferPool> buffers, const PictureFormats &formats, TextureFilter filter, int anisotropy);

} // namespace render
