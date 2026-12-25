// Tyre marks. Level of Detail Original: the game's own drawing of them. Maximum: seen four times as far, without steps, and more are kept.
#pragma once
#include "game/game.h"

namespace game {

void marks_begin();                                     // a frame begins: as many are kept as the setting says
void marks_draw(u32 world_to_clip, u32 view);           // in RenderClans' place

} // namespace game
