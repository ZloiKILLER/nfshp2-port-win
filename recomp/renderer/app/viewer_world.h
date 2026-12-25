// What stands and moves in the picture: the track, the cars on its grid, one or two that drive round, the car being looked at, the camera.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/car_parts.h"
#include "app/controls.h"
#include "app/free_camera.h"
#include "app/ride_along.h"
#include "app/seats.h"
#include "app/staged.h"
#include "app/weather_rules.h"

namespace app {

struct PlacedCar {
    const StagedCar *car = nullptr;
    CarPlacing placing;
};

class ViewerWorld {
public:
    // `grid`: the cars on the start grid, the first two of which drive. `all`: what C goes through.
    ViewerWorld(std::vector<std::string> grid, std::vector<std::string> all);

    // The new one is shown from the next step on. Gives back the old one, which no frame made from now on shows.
    std::unique_ptr<StagedTrack> take_track(std::unique_ptr<StagedTrack> track);
    void take_car(std::unique_ptr<StagedCar> car);
    void take_drivers(std::unique_ptr<StagedDrivers> drivers) { drivers_ = std::move(drivers); }
    std::vector<std::unique_ptr<StagedCar>> take_unused_cars();
    std::vector<std::string> wanted_cars();             // to be loaded: each named once

    void step(const Wishes &wishes, double seconds);
    void put_camera(const CameraPlace &place) { camera_.put(place); }
    void set_flying_speed(float metres_a_second) { camera_.set_speed(metres_a_second); }

    const StagedTrack *track() const { return track_.get(); }
    const FreeCamera &camera() const { return camera_; }
    const std::vector<PlacedCar> &cars() const { return cars_; }        // as of the last step
    const StagedDrivers *drivers() const { return drivers_.get(); }     // null: not there yet
    const Weather &weather() const { return weather_; }
    int weather_choice() const { return weather_choice_; }
    double seconds() const { return seconds_; }
    double previous_seconds() const { return previous_seconds_; }
    const std::string &car_looked_at() const { return shown_name_; }    // C's; empty: none
    const std::string &hint() const { return hint_; }                   // why the last key did nothing; empty: it did

    static CameraPlace start_camera(const world::TrackScene &scene);

private:
    struct Driving {
        RoadDriver driver;
        CarPose before;
        RoadLoop::Spot spot_before;
    };
    const StagedCar *find(const std::string &name) const;
    void start_or_stop(std::size_t which);
    float lane_for(std::size_t which) const;
    void show_next_car(int by);
    void ride_along(bool asked);
    void place_cars();

    std::unique_ptr<StagedTrack> track_;
    std::map<std::string, std::unique_ptr<StagedCar>> loaded_;
    std::unique_ptr<StagedDrivers> drivers_;
    std::vector<std::string> grid_, all_, asked_;
    std::array<std::optional<Driving>, 2> driving_;
    std::vector<RoadLoop::Spot> places_;                // of the start grid, on the road; empty if that is elsewhere
    float room_left_ = 0, room_right_ = 0;              // for a car beside the way's middle there, metres
    std::optional<std::size_t> riding_;                 // the one of driving_ the camera flies along with
    RideAlong ride_;

    std::string shown_name_;                            // the car C put before the camera
    std::optional<CarPose> shown_pose_;
    std::map<std::string, int> paints_;

    FreeCamera camera_;
    Weather weather_;
    int weather_choice_ = 0;
    double seconds_ = 0, previous_seconds_ = 0;
    bool placed_ = false;                               // on this track, by a step before
    std::vector<PlacedCar> cars_;
    std::string hint_;
};

} // namespace app
