// The colours of the marks on a race's minimap, as the player has them: data\replace\minimap.ini, which the mod tool writes. A line a mark,
// "rival = #FF6900", as it is seen on the map; a mark that is not named there keeps the game's own colour.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace app {

inline constexpr std::size_t kMapMarks = 9;
inline constexpr std::array<std::string_view, kMapMarks> kMapMarkNames = {          // in the game's order (TrackMapMarkerTypes)
    "player1", "player2", "cop_player", "rival", "cop", "ghost", "start", "pursued", "roadblock"};

// How light the picture of a mark is: the cars' are white, the start line's and the roadblocks' grey.
inline constexpr std::array<int, kMapMarks> kMapMarkLight = {255, 255, 255, 255, 255, 255, 131, 255, 131};

using MapMarkColour = std::array<std::uint8_t, 3>;      // as the game has them: red, green, blue, 128 is the picture as it is
using MapMarkColours = std::array<std::optional<MapMarkColour>, kMapMarks>;

MapMarkColours read_map_colours(std::string_view text);

} // namespace app
