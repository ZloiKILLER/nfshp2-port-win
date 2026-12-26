// What the test looks at in a converted track.
#pragma once
#include <array>
#include <set>
#include <string>

#include "import/loading.h"
#include "import/world/track_report.h"

// Every id points at something, every number is one, every thing is in one section and one box.
void check_closed(const world::TrackScene &scene);
// The start grid, the road under it, zones, weather, sun, lights.
void check_surroundings(const world::TrackScene &scene, const disc::TrackReport &report);

struct Compared {
    int models = 0, pictures = 0, vertices = 0;
    std::size_t texels = 0;
};
// With what a second reader found (samples.h).
void compare_with_samples(const world::TrackScene &scene, Compared &compared);

// Pictures of data/replace, good and bad, a track file with pictures nobody can read, and one with things nobody knows: in a data folder made for it under `folder`.
void check_replacement(const core::FileTree &data, core::JobPool &jobs, const std::string &folder);

// Which of the far things a view of the whole track shows. Counts them by disc::FarThing; copies: the models that are near ones under another name.
void count_far_things(const world::TrackScene &scene, std::array<int, 5> &counts, std::set<std::string> &copies);

// The flags of tracks 61 to 66: each waves by itself, and nothing else of the tracks starts anywhere but at the clock's start.
void check_flags(const world::TrackScene &scene);

// Two signs in one place on tracks 61, 62, 64 and 65: the game shows "speed limit 60", and the other is left out. They are the only such pair of the disc.
bool stands_over_another(const world::TrackScene &scene, const world::Instance &instance);
void check_doubled_sign(const world::TrackScene &scene, const disc::TrackReport &report);

// What a car can knock over stands in its own size, whatever the file says: the "bridge is closed" signs of tracks 61 and 64 among them. The same
// signs on 62, 63, 65 and 66 cannot be knocked over and keep the file's size.
void check_own_size(const world::TrackScene &scene, const disc::TrackReport &report);

// Which of two surfaces in one plane is on top: in made-up scenes, and on a track.
void check_order_of_doubles();
void check_doubles(const world::TrackScene &scene, const disc::TrackReport &report, core::JobPool &jobs, int &pairs_seen_again);

void check_fog();

// Every surface of every track file, also of models nothing places, has its material class.
void check_surfaces(const core::FileTree &data, core::JobPool &jobs);
