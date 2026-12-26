#include "app/loader.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "core/log.h"
#include "import/cars.h"
#include "import/drivers.h"
#include "import/loading.h"
#include "import/sounds.h"
#include "import/tracks.h"
#include "platform/clock.h"

namespace app {
namespace {

// What the card has is not kept twice.
void drop_uploaded(world::AssetLibrary &assets)
{
    for (world::Texture &t : assets.textures) t.rgba = {};
    for (world::Mesh &m : assets.meshes) {
        m.vertices = {};
        m.indices = {};
        m.bones = {};
    }
}

core::Result<std::unique_ptr<StagedTrack>> stage_track(render::Renderer &renderer, const core::FileTree &data, core::JobPool &jobs, TrackWish wish)
{
    const double began = platform::now_seconds();
    auto staged = std::make_unique<StagedTrack>();
    {
        disc::Loading loading(data, jobs);
        auto scene = disc::load_track(loading, wish.number, wish.direction);
        for (const std::string &trouble : loading.troubles()) core::log_warning("{}", trouble);
        if (!scene) return core::Error{scene.error()};
        staged->scene = std::move(*scene);
        auto sounds = disc::load_sound_bank(loading, staged->scene.sounds.bank);
        if (sounds) staged->sounds = std::move(*sounds);
        else core::log_warning("track {} is silent: {}", wish.number, sounds.error());
    }
    const double read = platform::now_seconds();
    world::TrackScene &scene = staged->scene;
    const auto library = renderer.add_library(scene.assets);
    if (!library) return core::Error{std::format("track {}: {}", wish.number, library.error())};
    staged->library = *library;
    for (world::Instance &i : scene.instances) i.library = staged->library;
    if (scene.sky) scene.sky->library = staged->library;
    if (scene.reflection_sky) scene.reflection_sky->library = staged->library;
    const auto scenery = renderer.add_scenery(staged->library, scene.instances, scene.ranks);
    if (!scenery) {
        renderer.remove_library(staged->library);
        return core::Error{std::format("track {}: {}", wish.number, scenery.error())};
    }
    staged->scenery = *scenery;
    const double uploaded = platform::now_seconds();
    staged->ground = GroundMap(scene.ground);
    if (!scene.start_grid.empty()) staged->road = find_road(staged->ground, scene.start_grid.front().pose);
    staged->plan = SpeedPlan(staged->road);
    drop_uploaded(scene.assets);
    scene.ground = {};
    staged->seconds = platform::now_seconds() - began;
    core::log_info("track {} {}: {:.2f} s (reading {:.2f}, to the card {:.2f}); {} textures, {} meshes, {} instances; {} road of {:.0f} m", wish.number,
                   scene.name, staged->seconds, read - began, uploaded - read, scene.assets.textures.size(), scene.assets.meshes.size(), scene.instances.size(),
                   staged->road.empty() ? "no" : staged->road.closed() ? "a closed" : "an open", staged->road.length());
    return staged;
}

core::Result<std::unique_ptr<StagedDrivers>> stage_drivers(render::Renderer &renderer, const core::FileTree &data, core::JobPool &jobs)
{
    disc::Loading loading(data, jobs);
    auto drivers = disc::load_drivers(loading);
    if (!drivers) return core::Error{drivers.error()};
    const auto library = renderer.add_library(drivers->assets);
    if (!library) return core::Error{"drivers: " + library.error()};
    drop_uploaded(drivers->assets);
    return std::make_unique<StagedDrivers>(seat_drivers(std::move(*drivers), *library));
}

core::Result<std::unique_ptr<StagedCar>> stage_car(render::Renderer &renderer, const core::FileTree &data, core::JobPool &jobs, const std::string &name)
{
    const double began = platform::now_seconds();
    auto staged = std::make_unique<StagedCar>();
    {
        disc::Loading loading(data, jobs);
        auto car = disc::load_car(loading, name);
        if (!car) return core::Error{car.error()};
        staged->model = std::move(*car);
    }
    const auto library = renderer.add_library(staged->model.assets);
    if (!library) return core::Error{std::format("car {}: {}", name, library.error())};
    staged->library = *library;
    staged->shape = shape_of(staged->model);
    drop_uploaded(staged->model.assets);
    core::log_info("car {}: {:.2f} s; {} textures, {} parts, {} skins", name, platform::now_seconds() - began, staged->model.assets.textures.size(),
                   staged->model.parts.size(), staged->model.skins.size());
    return staged;
}

} // namespace

struct Loader::State {
    render::Renderer &renderer;
    const core::FileTree &data;
    core::JobPool &jobs;

    std::mutex lock;
    std::condition_variable changed;
    bool ends = false;
    std::optional<TrackWish> track;
    std::deque<std::string> cars;
    std::vector<std::unique_ptr<StagedTrack>> old_tracks;
    std::vector<std::unique_ptr<StagedCar>> old_cars;
    std::string doing;                                  // what the thread is at
    bool drivers_read = false;
    News news;
    std::thread thread;                                 // last: it uses all of the above

    State(render::Renderer &r, const core::FileTree &d, core::JobPool &j) : renderer(r), data(d), jobs(j), thread([this] { work(); }) {}

    void clear_old(std::unique_lock<std::mutex> &held)
    {
        while (!old_tracks.empty() || !old_cars.empty()) {
            const auto tracks = std::exchange(old_tracks, {});
            const auto old = std::exchange(old_cars, {});
            held.unlock();
            for (const auto &t : tracks) {
                renderer.remove_scenery(t->scenery);
                renderer.remove_library(t->library);
            }
            for (const auto &c : old) renderer.remove_library(c->library);
            held.lock();
        }
    }

    void work()
    {
        std::unique_lock held(lock);
        for (;;) {
            changed.wait(held, [this] { return ends || track || !cars.empty() || !old_tracks.empty() || !old_cars.empty(); });
            clear_old(held);                            // room on the card first
            if (ends) return;
            if (track) {
                const TrackWish wish = *std::exchange(track, std::nullopt);
                doing = std::format("track {}", wish.number);
                held.unlock();
                auto staged = stage_track(renderer, data, jobs, wish);
                held.lock();
                if (!staged) news.troubles.push_back(staged.error());
                else if (news.track) old_tracks.push_back(std::exchange(news.track, std::move(*staged)));       // nobody came for the last one
                else news.track = std::move(*staged);
            } else if (!cars.empty()) {
                const std::string name = std::move(cars.front());
                cars.pop_front();
                doing = "car " + name;
                held.unlock();
                if (!std::exchange(drivers_read, true)) {
                    auto drivers = stage_drivers(renderer, data, jobs);
                    held.lock();
                    if (drivers) news.drivers = std::move(*drivers);
                    else news.troubles.push_back(drivers.error());
                    held.unlock();
                }
                auto staged = stage_car(renderer, data, jobs, name);
                held.lock();
                if (staged) news.cars.push_back(std::move(*staged));
                else news.troubles.push_back(staged.error());
            }
            doing.clear();
            changed.notify_all();
        }
    }
};

Loader::Loader(render::Renderer &renderer, const core::FileTree &data, core::JobPool &jobs) : state_(std::make_unique<State>(renderer, data, jobs)) {}

Loader::~Loader()
{
    {
        const std::lock_guard held(state_->lock);
        state_->ends = true;
    }
    state_->changed.notify_all();
    state_->thread.join();
}

void Loader::ask(TrackWish track)
{
    {
        const std::lock_guard held(state_->lock);
        state_->track = track;
    }
    state_->changed.notify_all();
}

void Loader::ask(const std::string &car)
{
    {
        const std::lock_guard held(state_->lock);
        if (std::find(state_->cars.begin(), state_->cars.end(), car) == state_->cars.end()) state_->cars.push_back(car);
    }
    state_->changed.notify_all();
}

void Loader::give_back(std::unique_ptr<StagedTrack> track)
{
    if (!track) return;
    {
        const std::lock_guard held(state_->lock);
        state_->old_tracks.push_back(std::move(track));
    }
    state_->changed.notify_all();
}

void Loader::give_back(std::unique_ptr<StagedCar> car)
{
    if (!car) return;
    {
        const std::lock_guard held(state_->lock);
        state_->old_cars.push_back(std::move(car));
    }
    state_->changed.notify_all();
}

Loader::News Loader::take()
{
    const std::lock_guard held(state_->lock);
    return std::exchange(state_->news, {});
}

std::string Loader::doing() const
{
    const std::lock_guard held(state_->lock);
    if (!state_->doing.empty()) return state_->doing;
    if (state_->track) return std::format("track {}", state_->track->number);
    return state_->cars.empty() ? std::string() : "car " + state_->cars.front();
}

void Loader::wait()
{
    std::unique_lock held(state_->lock);
    state_->changed.wait(held, [this] { return !state_->track && state_->cars.empty() && state_->doing.empty(); });
}

} // namespace app
