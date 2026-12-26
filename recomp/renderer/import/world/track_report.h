// What a track's conversion met: for the log, and for the test that converts all of them.
#pragma once
#include <string>
#include <vector>

#include "import/tracks.h"
#include "import/world/double_surfaces.h"

namespace disc {

struct TrackReport {
    int solids = 0;                     // in the file
    int placed_solids = 0;              // of them made into meshes
    int sections = 0;
    int places = 0;                     // things standing in the sections, both directions
    int other_direction = 0;            // left out: they stand there only when driven the other way
    int never_drawn = 0;
    int under_another = 0;              // left out: a thing of the same shape with other pictures stands in the same place, and the game shows that one
    int without_model = 0;              // left out: their models are in no file, the game draws nothing there
    int hole_in_levels = 0;             // kinds with a model in no file and a farther one that is there: that one is shown for both
    int raised_in_reflection = 0;       // stand two metres higher in the reflection
    int listed_again = 0;               // things already placed that stand in another section's list as well
    int mirrored = 0;                   // placements that turn left into right
    int unstretched = 0;                // things a car can knock over that the file has larger or smaller than they are, both directions
    int moving = 0;                     // models with a motion of their own
    int waiting = 0;                    // of them those that wait for a car to touch them
    int flip_books = 0;
    int missing_motions = 0;
    int reflecting_unlit = 0;           // materials that reflect on surfaces with their light in the vertices: see surface_rule.h
    int zones_naming_no_section = 0;
    int flat_ground = 0;                // ground triangles without an area, left out
    int start_places_off_ground = 0;
    int markers_off_ground = 0;         // their height is 0
    int other_weather = 0;              // regions of a kind the game does not know
    // Of a track somebody changed; the disc's have none. The track comes all the same.
    int unknown_scenery_bits = 0;       // things with bits the game does not know: those bits are not heeded
    int unknown_ground_bits = 0;        // likewise the ground's polygons
    int unknown_lights = 0;             // left out
    int second_places = 0;              // models that stand in the world as they are and are listed at another place too
    float fog_error = 0;                // the most the smooth curve is off the game's table, as a part of the fog's amount
    std::vector<std::string> missing_models;            // name hashes: placed, but in no file
    std::vector<std::string> missing_pictures;          // name hashes: the game shows a stand-in, and so does the scene
    DoubleSurfaces doubles;             // surfaces in one plane
    double seconds = 0, seconds_models = 0, seconds_pictures = 0;
};

// load_track with the report.
core::Result<world::TrackScene> convert_track(Loading &loading, int number, world::Direction direction, TrackReport &report);

} // namespace disc
