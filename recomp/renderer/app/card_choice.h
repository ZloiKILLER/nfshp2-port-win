// Which card draws: the player writes a part of its name, in any letters.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "render/renderer.h"

namespace app {

// The full name of the first card that `word` is a part of; `word` itself if there is none, so that the renderer says so.
std::string full_card_name(const std::vector<render::DeviceInfo> &cards, const std::string &word);
std::string find_card(const std::string &word, render::CardApi api);

std::optional<render::CardApi> renderer_called(const std::string &word);
const char *name_of(render::CardApi api);

} // namespace app
