#include "app/card_choice.h"

#include "app/words.h"

namespace app {

std::string full_card_name(const std::vector<render::DeviceInfo> &cards, const std::string &word)
{
    if (word.empty()) return word;
    for (const render::DeviceInfo &c : cards)
        if (holds_word(c.name, word)) return c.name;
    return word;
}

std::string find_card(const std::string &word, render::CardApi api)
{
    if (word.empty()) return word;
    const auto cards = render::list_devices(api);
    return cards ? full_card_name(*cards, word) : word;
}

std::optional<render::CardApi> renderer_called(const std::string &word)
{
    for (const render::CardApi api : {render::CardApi::vulkan, render::CardApi::direct3d11})
        if (same_word(word, name_of(api))) return api;
    return std::nullopt;
}

const char *name_of(render::CardApi api) { return api == render::CardApi::direct3d11 ? "direct3d11" : "vulkan"; }

} // namespace app
