// The player's colours of the minimap's marks: the file as the mod tool writes it, as a person may, and what is no colour.
#include "app/map_colours.h"
#include "app/test/parts.h"
#include "core/testing.h"

using app::MapMarkColour;
using app::read_map_colours;

void test_map_colours()
{
    const auto named = [](const app::MapMarkColours &c) {
        std::size_t n = 0;
        for (const auto &one : c) n += one.has_value();
        return n;
    };
    const auto made = read_map_colours("; the marks\r\nrival = #FF0080\r\nroadblock = #FFFFFF\r\n");
    CHECK(named(made) == 2);
    CHECK(made[3] == MapMarkColour({128, 0, 64}));
    CHECK(made[8] == MapMarkColour({249, 249, 249}));       // its picture is half as light: the same white is seen

    const auto by_hand = read_map_colours("\xEF\xBB\xBFPlayer1=#ff8000\n  Cop_Player\t=  #010203  \n\nghost = #00FF00\nghost = #0000FF");
    CHECK(named(by_hand) == 3);
    CHECK(by_hand[0] == MapMarkColour({128, 64, 0}));
    CHECK(by_hand[2] == MapMarkColour({1, 1, 2}));
    CHECK(by_hand[5] == MapMarkColour({0, 0, 128}));        // the last of two

    CHECK(named(read_map_colours("")) == 0);
    CHECK(named(read_map_colours("rival\nrival =\nrival = red\nrival = #12345\nrival = #GG0000\nrival = FF0000\nrivals = #FF0000\n= #FF0000")) == 0);
}
