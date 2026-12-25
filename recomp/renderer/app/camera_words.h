// A camera's place written as a word: for --shot, and for the log so that a place can be found again.
#pragma once
#include <string>
#include <vector>

#include "app/free_camera.h"
#include "app/viewer_world.h"
#include "core/result.h"
#include "world/track.h"

namespace app {

// start; the number (from 0) or the name of one of the track's cameras; x,y,z,heading,pitch[,angle] in metres and degrees.
core::Result<CameraPlace> read_camera(const world::TrackScene &scene, const std::string &word);
// car,N,AWAY,HEIGHT,TURN: car N of `cars`, looked at from AWAY metres off and HEIGHT above, TURN degrees round it: 0 its front, 90 its left.
bool is_camera_by_car(const std::string &word);
core::Result<CameraPlace> read_camera_by_car(const std::vector<PlacedCar> &cars, const std::string &word);
std::string write_camera(const CameraPlace &place);

} // namespace app
