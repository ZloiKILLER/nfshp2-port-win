// A box with a text and a button: for the one case when the program cannot show anything itself.
#pragma once
#include <string_view>

namespace platform {

void show_message(std::string_view title, std::string_view text);      // returns when the player has closed it

} // namespace platform
