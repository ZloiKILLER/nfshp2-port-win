// Small helpers for words the player writes: in the settings file and after the program's name.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace app {

std::string lower(std::string_view text);
bool same_word(std::string_view a, std::string_view b);                 // whatever the case of the letters
bool holds_word(std::string_view text, std::string_view part);          // the same
std::vector<std::string> split(std::string_view text, std::string_view at);     // at any of these signs; no empty pieces
std::optional<double> number_of(std::string_view text);                 // the whole of it a number, with a dot

} // namespace app
