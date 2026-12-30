#include "app/map_colours.h"

#include <algorithm>

namespace app {
namespace {

std::string_view trimmed(std::string_view s)
{
    constexpr std::string_view kBlank = " \t\r\xEF\xBB\xBF";        // and the mark some editors begin a file with
    const std::size_t first = s.find_first_not_of(kBlank);
    return first == s.npos ? std::string_view() : s.substr(first, s.find_last_not_of(kBlank) - first + 1);
}

char small(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

int digit(char c)
{
    c = small(c);
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// #RRGGBB, as it is seen where the mark's picture is lightest.
std::optional<MapMarkColour> colour(std::string_view s, int light)
{
    if (s.size() != 7 || s[0] != '#') return {};
    MapMarkColour out{};
    for (std::size_t i = 0; i < 3; ++i) {
        const int high = digit(s[1 + 2 * i]), low = digit(s[2 + 2 * i]);
        if (high < 0 || low < 0) return {};
        out[i] = static_cast<std::uint8_t>(((high * 16 + low) * 128 + light / 2) / light);
    }
    return out;
}

} // namespace

MapMarkColours read_map_colours(std::string_view text)
{
    MapMarkColours out;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const std::size_t is = line.find('=');
        if (is == line.npos) continue;
        const std::string_view name = trimmed(line.substr(0, is));
        const auto mark = std::ranges::find_if(kMapMarkNames, [&](std::string_view n) { return std::ranges::equal(n, name, {}, {}, small); });
        if (mark == kMapMarkNames.end()) continue;
        const auto which = static_cast<std::size_t>(mark - kMapMarkNames.begin());
        if (const auto c = colour(trimmed(line.substr(is + 1)), kMapMarkLight[which])) out[which] = c;
    }
    return out;
}

} // namespace app
