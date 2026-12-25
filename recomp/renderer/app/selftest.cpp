#include "app/selftest.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <unordered_set>
#include <vector>

#include "app/card_choice.h"
#include "app/lists.h"
#include "app/program_files.h"
#include "app/road_loop.h"
#include "app/shot.h"
#include "app/try_ride.h"
#include "app/viewer_settings.h"
#include "app/words.h"
#include "core/log.h"
#include "import/cars.h"
#include "import/loading.h"
#include "import/sounds.h"
#include "import/tracks.h"
#include "platform/clock.h"
#include "render/renderer.h"

namespace app {
namespace {

int colours_in(const core::Image &picture)
{
    std::unordered_set<std::uint32_t> seen;
    for (std::size_t i = 0; i + 3 < picture.rgba.size(); i += 4)
        seen.insert(static_cast<std::uint32_t>(picture.rgba[i] | picture.rgba[i + 1] << 8 | picture.rgba[i + 2] << 16));
    return static_cast<int>(seen.size());
}

// On every card, by each way to talk to it, the player's track after another one was shown, under the eyes of the system's own checks.
int try_cards(const core::FileTree &data, const ViewerSettings &settings)
{
    const std::vector<disc::TrackInfo> tracks = disc::list_tracks(data);
    const auto other = std::find_if(tracks.begin(), tracks.end(), [&](const disc::TrackInfo &t) { return t.number != settings.track.number; });
    int failed = 0, tried = 0;
    for (const render::CardApi api : {render::CardApi::vulkan, render::CardApi::direct3d11}) {
        const auto cards = render::list_devices(api);
        if (!cards) {
            core::log_info("no card by {}: {}", name_of(api), cards.error());
            continue;
        }
        for (const render::DeviceInfo &card : *cards) {
            const std::string name = card.name + " by " + name_of(api);
            if (!card.lacks.empty()) {
                core::log_info("{}: it lacks {}", name, card.lacks);
                continue;
            }
            ++tried;
            ShotOptions o;
            o.track = settings.track.number;
            o.camera = "start";
            o.card = card.name;
            o.api = api;
            o.width = 640;
            o.height = 360;
            o.after = 1;
            o.from = other == tracks.end() ? 0 : other->number;
            o.checks = true;
            const double began = platform::now_seconds();
            const auto shot = take_shot(o, settings, data);
            if (!shot) {
                core::log_error("{}: {}", name, shot.error());
                ++failed;
                continue;
            }
            const int colours = colours_in(shot->picture);
            constexpr int kFewest = 1000;               // a picture of a track has thousands
            const bool good = colours >= kFewest;
            core::write_log(good ? core::LogLevel::info : core::LogLevel::error,
                            std::format("{}: track {} after track {}, {} colours, card {:.2f} ms, {:.1f} s in all", name, o.track, o.from, colours, shot->times.gpu_ms, platform::now_seconds() - began));
            failed += good ? 0 : 1;
        }
    }
    if (tried == 0) core::log_error("no card can draw");
    return tried == 0 ? 1 : failed;
}

// The sounds of the surroundings that its bank does not have; -1: there is no bank.
int unknown_sounds(disc::Loading &loading, const world::Soundscape &scape)
{
    const auto bank = disc::load_sound_bank(loading, scape.bank);
    if (!bank) return -1;
    auto known = [&](const std::string &name) { return std::any_of(bank->samples.begin(), bank->samples.end(), [&](const world::Sample &s) { return same_word(s.name, name); }); };
    return static_cast<int>(std::count_if(scape.loops.begin(), scape.loops.end(), [&](const auto &l) { return !known(l.sample); }) +
                            std::count_if(scape.one_shots.begin(), scape.one_shots.end(), [&](const auto &s) { return !known(s.sample); }));
}

int try_music(const core::FileTree &data)
{
    int failed = 0;
    for (const disc::MusicInfo &tune : disc::list_music(data)) {
        auto music = disc::open_music(data, tune.number);
        std::vector<std::int16_t> start(2 * 48000);
        const std::size_t got = music ? (*music)->read(start) : 0;
        const bool good = got > 0 && std::any_of(start.begin(), start.end(), [](std::int16_t s) { return s > 300; });
        core::write_log(good ? core::LogLevel::info : core::LogLevel::error, std::format("tune {} {} - {}: {}", tune.number, tune.artist, tune.title, good ? "it sounds" : "silent"));
        failed += good ? 0 : 1;
    }
    return failed;
}

// Metres of the way with nothing under a car's wheels, on either side of its middle.
float road_without_ground(const GroundMap &ground, const RoadLoop &road)
{
    constexpr float kEach = 2, kWheels = 2.5f;
    float metres = 0;
    for (float d = 0; d < road.length(); d += kEach) {
        const RoadLoop::Place p = road.at(d);
        const core::Vec3 left{-std::sin(p.heading) * kWheels, std::cos(p.heading) * kWheels, 0};
        if (!ground.under(p.position, 2, 4) || !ground.under(p.position + left, 2, 4) || !ground.under(p.position - left, 2, 4)) metres += kEach;
    }
    return metres;
}

// The shapes of the cars that stand on the grid.
std::vector<CarShape> shapes_of(const core::FileTree &data, core::JobPool &jobs, const std::vector<std::string> &cars)
{
    std::vector<CarShape> shapes;
    for (const std::string &name : cars) {
        disc::Loading loading(data, jobs);
        const auto car = disc::load_car(loading, name);
        shapes.push_back(car ? shape_of(*car) : CarShape());
    }
    return shapes;
}

int try_tracks(const core::FileTree &data, core::JobPool &jobs, const std::vector<std::string> &cars)
{
    const std::vector<CarShape> shapes = shapes_of(data, jobs, cars);
    int failed = 0;
    for (const disc::TrackInfo &t : disc::list_tracks(data))
        for (const world::Direction direction : {world::Direction::forward, world::Direction::backward}) {
            const double began = platform::now_seconds();
            disc::Loading loading(data, jobs);
            auto scene = disc::load_track(loading, t.number, direction);
            if (!scene) {
                core::log_error("{}", scene.error());
                ++failed;
                continue;
            }
            const double read = platform::now_seconds() - began;
            auto staged = std::make_unique<StagedTrack>();
            staged->ground = GroundMap(scene->ground);
            if (!scene->start_grid.empty()) staged->road = find_road(staged->ground, scene->start_grid.front().pose);
            staged->plan = SpeedPlan(staged->road);
            const RoadLoop road = staged->road;
            const int strange = unknown_sounds(loading, scene->sounds);
            const float gaps = road_without_ground(staged->ground, road);
            constexpr float kMostGaps = 15;             // there are seams in the tracks' ground
            const bool good = !scene->instances.empty() && !road.empty() && gaps < kMostGaps && strange == 0;
            core::write_log(good ? core::LogLevel::info : core::LogLevel::error,
                            std::format("track {} {} {}: {:.2f} s, {} instances, {} places on the grid, {} road of {:.0f} m, {:.0f} m of it without ground, {} sounds, {} of them unknown", t.number, t.name,
                                        direction == world::Direction::forward ? "forward" : "backward", read, scene->instances.size(), scene->start_grid.size(),
                                        road.empty() ? "no" : road.closed() ? "a closed" : "an open", road.length(), gaps, scene->sounds.loops.size() + scene->sounds.one_shots.size(), strange));
            staged->scene = std::move(*scene);
            const RideFound ride = try_ride(std::move(staged), cars, shapes, 90);
            core::write_log(ride.good() ? core::LogLevel::info : core::LogLevel::error,
                            std::format("track {} {}, a ride of {:.0f} s: the camera at most {:.1f} m from its car, at least {:.1f} m above the ground, {} steps with a car inside another",
                                        t.number, direction == world::Direction::forward ? "forward" : "backward", ride.seconds, ride.farthest, ride.lowest, ride.through));
            failed += (good ? 0 : 1) + (ride.good() ? 0 : 1);
        }
    return failed;
}

int try_cars(const core::FileTree &data, core::JobPool &jobs)
{
    int failed = 0;
    for (const std::string &name : disc::list_cars(data)) {
        disc::Loading loading(data, jobs);
        const auto car = disc::load_car(loading, name);
        if (!car) {
            core::log_error("{}", car.error());
            ++failed;
            continue;
        }
        core::log_info("car {}: {} parts, {} skins, {} lamps", name, car->parts.size(), car->skins.size(), car->lamps.size());
    }
    return failed;
}

} // namespace

int run_selftest(bool everything)
{
    show_version();
    core::open_log(program_file("speed2.log"));
    core::echo_log_to_console(true);
    platform::SettingsFile file(program_file("speed2.ini"));
    const ViewerSettings settings = read_settings(file);
    const core::FileTree data = game_data(file);
    int failed = try_cards(data, settings);
    if (everything) {
        core::JobPool jobs;
        failed += try_tracks(data, jobs, settings.grid) + try_cars(data, jobs) + try_music(data);
    }
    core::log_info("self-test: {}", failed ? std::format("{} failed", failed) : "all good");
    return failed ? 1 : 0;
}

} // namespace app
