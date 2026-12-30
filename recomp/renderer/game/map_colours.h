// The minimap's marks: the player's own colours of them (data\replace\minimap.ini), and who is who on the LAN.
#pragma once
struct Ctx;

namespace game {

void colour_map_marks();            // before the map is drawn: the game fills its table of them anew in each race
void mark_who_it_is(Ctx &c);          // TrackMap::DrawMarker is called: a racer of the computer's may be another player

} // namespace game
