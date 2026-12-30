#include "game/map_colours.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "app/map_colours.h"
#include "game/addresses.h"
#include "host.h"
#include "lan.h"
#include "ps2.h"

namespace game {
namespace {

app::MapMarkColours read_file()
{
    namespace fs = std::filesystem;
    const char *env = std::getenv("HP2_REPLACE");
    std::ifstream file((env && *env ? fs::path(env) : fs::path(host_exe_dir()) / "data" / "replace") / "minimap.ini", std::ios::binary);
    if (!file) return {};
    const app::MapMarkColours marks = app::read_map_colours(std::string(std::istreambuf_iterator<char>(file), {}));
    int own = 0;
    for (const auto &mark : marks) own += mark.has_value();
    fprintf(stderr, "minimap.ini: %d of the map's marks have colours of their own\n", own);
    return marks;
}

} // namespace

void colour_map_marks()
{
    static const app::MapMarkColours marks = read_file();
    for (std::size_t i = 0; i < marks.size(); ++i)
        if (marks[i])
            for (std::size_t k = 0; k < 3; ++k) SB(var::TrackMapMarkerInfo + static_cast<u32>(i * 3 + k), (*marks[i])[k]);
}

void mark_who_it_is(Ctx &c)
{
    constexpr u32 kRival = var::TrackMapMarkerInfo + 3 * 3, kPlaceInCar = 96;
    const int mark = c.r[9].w[0] == kRival ? lan_map_mark(c.r[5].w[0] - kPlaceInCar) : -1;
    if (mark < 0) return;
    c.r[9].d[0] = var::TrackMapMarkerInfo + static_cast<u32>(3 * mark);
    c.r[10].d[0] = 2;                   // over the computer's, 5, and under our own, 1: where the game has the second player
}

} // namespace game
