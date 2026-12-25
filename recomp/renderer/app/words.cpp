#include "app/words.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace app {

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

bool same_word(std::string_view a, std::string_view b) { return lower(a) == lower(b); }
bool holds_word(std::string_view text, std::string_view part) { return lower(text).find(lower(part)) != std::string::npos; }

std::vector<std::string> split(std::string_view text, std::string_view at)
{
    std::vector<std::string> out;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find_first_of(at), text.size());
        if (end > 0) out.emplace_back(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return out;
}

std::optional<double> number_of(std::string_view text)
{
    // strtod, for arm64's library has no from_chars for floating numbers; it would also take spaces, "+1", "0x10" and "inf".
    if (text.empty() || text.find_first_not_of("0123456789.-eE+") != std::string_view::npos || text.front() == '+') return std::nullopt;
    const std::string s(text);
    char *end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(value)) return std::nullopt;
    return value;
}

} // namespace app
