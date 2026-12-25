// Reads tracks and cars on a thread of its own and puts them on the card, while the pictures of the old track go on.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "app/seats.h"
#include "app/staged.h"
#include "core/files.h"
#include "core/jobs.h"
#include "render/renderer.h"

namespace app {

struct TrackWish {
    int number = 0;
    world::Direction direction = world::Direction::forward;
    friend bool operator==(TrackWish, TrackWish) = default;
};

class Loader {
public:
    Loader(render::Renderer &renderer, const core::FileTree &data, core::JobPool &jobs);
    ~Loader();                                          // finishes what it is at, forgets the rest
    Loader(const Loader &) = delete;
    Loader &operator=(const Loader &) = delete;

    void ask(TrackWish track);                          // the newest wins; tracks go before cars
    void ask(const std::string &car);
    // Off the card, when no picture shows it any more. Tracks and cars still held when the loader ends go with the renderer.
    void give_back(std::unique_ptr<StagedTrack> track);
    void give_back(std::unique_ptr<StagedCar> car);

    struct News {
        std::unique_ptr<StagedTrack> track;             // the one asked for last
        std::vector<std::unique_ptr<StagedCar>> cars;
        std::unique_ptr<StagedDrivers> drivers;         // once, before the first car
        std::vector<std::string> troubles;              // what could not be loaded and why
    };
    News take();
    std::string doing() const;                          // "track 11", empty: nothing left to do
    void wait();                                        // until there is nothing left to do

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace app
