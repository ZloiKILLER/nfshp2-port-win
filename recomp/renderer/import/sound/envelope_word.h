// A bank's packed envelope as stages in seconds.
#pragma once
#include <cstdint>

#include "world/sound.h"

namespace disc {

// Only the attack and the release of the word are used, as the game does; 0 stands for the game's usual one.
world::Envelope envelope_from_word(std::uint32_t word);

} // namespace disc
