#include "app/shot.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>

#include "app/camera_words.h"
#include "app/card_choice.h"
#include "app/program_files.h"
#include "app/step_clock.h"
#include "app/words.h"
#include "core/log.h"
#include "import/loading.h"
#include "platform/clock.h"

namespace app {
namespace {

std::optional<int> weather_number(const std::string &word)
{
    if (word.empty()) return 0;
    for (int i = 0; i < weather_choices(); ++i)
        if (same_word(word, weather_name(i))) return i;
    const auto n = number_of(word);
    return n && *n >= 0 && *n < weather_choices() ? std::optional(static_cast<int>(*n)) : std::nullopt;
}

double middle(std::vector<double> &of)
{
    const auto at = of.begin() + static_cast<std::ptrdiff_t>(of.size() / 2);
    std::nth_element(of.begin(), at, of.end());
    return *at;
}

// Loads the track and its cars into the world, as a player's key does.
core::Result<bool> go_to(Stage &stage, TrackWish track)
{
    stage.loader().ask(track);
    stage.loader().wait();
    const Stage::Arrived arrived = stage.take_news();   // the track; asks for the cars it lacks
    if (!arrived.track) return core::Error{arrived.troubles.empty() ? "no track came" : arrived.troubles.front()};
    for (const std::string &t : arrived.troubles) core::log_warning("{}", t);
    stage.loader().wait();
    for (const std::string &t : stage.take_news().troubles) core::log_warning("{}", t);
    return true;
}

core::Result<bool> draw_once(Stage &stage, const PictureRules &rules, const ShotOptions &options)
{
    if (const auto done = stage.submit(rules, options.width, options.height, nullptr); !done) return done;
    const render::DrawResult drawn = stage.renderer().draw(1);
    if (drawn != render::DrawResult::drawn) return core::Error{drawn == render::DrawResult::lost ? "the card was lost" : "the renderer drew nothing"};
    return true;
}

// The same view again and again, a step of the world before each picture, two in flight as in a race: an idle card needs a while to
// reach its speed.
core::Result<render::FrameTimes> measure(Stage &stage, const PictureRules &rules, const ShotOptions &options)
{
    render::Renderer &renderer = stage.renderer();
    const double seconds = options.measure;
    std::vector<double> card, processor;
    std::vector<std::vector<double>> passes;
    render::FrameTimes out;
    const double begins = platform::now_seconds(), counts_from = begins + seconds * 0.3;
    double now = begins;
    int pictures = 0;
    while (now < begins + seconds || pictures < 5) {
        stage.world().step(Wishes(), kStepSeconds);
        if (const auto done = stage.submit(rules, options.width, options.height, nullptr); !done) return core::Error{done.error()};
        if (renderer.draw(1) != render::DrawResult::drawn) return core::Error{"the card was lost while it was measured"};
        now = platform::now_seconds();
        if (now < counts_from) continue;
        ++pictures;
        out = renderer.times();
        card.push_back(out.gpu_ms);
        processor.push_back(out.cpu_ms);
        passes.resize(std::max(passes.size(), out.passes.size()));
        for (std::size_t i = 0; i < out.passes.size(); ++i) passes[i].push_back(out.passes[i].gpu_ms);
    }
    core::log_info("{} pictures in {:.1f} s, {:.1f} a second", pictures, now - counts_from, pictures / (now - counts_from));
    out.gpu_ms = middle(card);
    out.cpu_ms = middle(processor);
    for (std::size_t i = 0; i < out.passes.size(); ++i) out.passes[i].gpu_ms = middle(passes[i]);
    return out;
}

} // namespace

core::Result<Shot> take_shot(const ShotOptions &options, const ViewerSettings &settings, const core::FileTree &data)
{
    const auto weather = weather_number(options.weather);
    if (!weather) return core::Error{"no weather is called " + options.weather};

    render::RendererSetup setup;
    setup.width = options.width;
    setup.height = options.height;
    setup.api = options.api.value_or(settings.api);
    setup.gpu = find_card(options.card, setup.api);
    setup.settings = settings.render;
    setup.cache_folder = program_file("cache");
    setup.checks = options.checks;
    const int errors_before = core::logged_errors();
    auto made = Stage::create(setup, data, options.cars.empty() ? settings.grid : options.cars);
    if (!made) return core::Error{made.error()};
    Stage &stage = **made;
    core::log_info("card: {}", stage.renderer().device().name);

    const PictureRules rules = picture_rules(settings, options.width, options.height);
    if (options.from != 0) {
        if (const auto done = go_to(stage, {options.from}); !done) return core::Error{done.error()};
        for (int i = 0; i < 3; ++i) {
            stage.world().step(Wishes(), kStepSeconds);
            if (const auto done = draw_once(stage, rules, options); !done) return core::Error{done.error()};
        }
    }
    if (const auto done = go_to(stage, {options.track, options.backward ? world::Direction::backward : world::Direction::forward}); !done) return core::Error{done.error()};

    const auto put_camera = [&](const core::Result<CameraPlace> &camera) -> core::Result<bool> {
        if (!camera) return core::Error{camera.error()};
        stage.world().put_camera(*camera);
        core::log_info("camera: {}", write_camera(*camera));
        return true;
    };
    const bool by_car = is_camera_by_car(options.camera), rides = same_word(options.camera, "ride");
    if (const auto done = put_camera(read_camera(stage.world().track()->scene, by_car || rides ? "start" : options.camera)); !done) return core::Error{done.error()};
    Wishes first, second;
    first.drive_first = rides || options.after > 0;
    first.drive_second = options.after > 0 && !rides;
    second.ride_along = rides;
    const int steps = std::max(2, static_cast<int>(std::lround(options.after / kStepSeconds)));
    for (int i = 0; i < *weather; ++i) {
        Wishes w;
        w.next_weather = true;
        stage.world().step(w, kStepSeconds);
    }
    for (int i = 0; i < steps; ++i) stage.world().step(i == 0 ? first : i == 1 ? second : Wishes(), kStepSeconds);
    if (rides) core::log_info("camera: {}", write_camera(stage.world().camera().current()));
    if (by_car) {                                       // where the car is by now
        if (const auto done = put_camera(read_camera_by_car(stage.world().cars(), options.camera)); !done) return core::Error{done.error()};
        stage.world().step(Wishes(), kStepSeconds);
        stage.world().step(Wishes(), kStepSeconds);
    }

    const std::size_t asked = std::min(options.cars.empty() ? settings.grid.size() : options.cars.size(), stage.world().track()->scene.start_grid.size());
    if (stage.world().cars().size() != asked) return core::Error{std::format("{} cars were asked for, {} stand there", asked, stage.world().cars().size())};
    if (const int left = disc::Loading::running(); left != 0) return core::Error{std::format("{} loadings still run when the race begins", left)};
    core::log_info("the importer is at rest: 0 loadings; every picture and material of the track and its {} cars is known", stage.world().cars().size());

    // Three pictures: what is kept from picture to picture is then as it will stay, and the card's times are those of a warm one.
    for (int i = 0; i < 3; ++i)
        if (const auto done = draw_once(stage, rules, options); !done) return core::Error{done.error()};
    std::optional<render::FrameTimes> times;
    if (options.measure > 0) {
        const auto measured = measure(stage, rules, options);
        if (!measured) return core::Error{measured.error()};
        times = *measured;
    }
    auto picture = stage.renderer().read_picture();
    if (!picture) return core::Error{picture.error()};
    if (options.checks && core::logged_errors() != errors_before) return core::Error{"the checks of how the card is talked to complained"};
    return Shot{std::move(*picture), times ? *times : stage.renderer().times()};
}

int run_shot(const ShotOptions &options)
{
    core::open_log(program_file("speed2.log"));
    core::echo_log_to_console(true);
    platform::SettingsFile file(program_file("speed2.ini"));
    const ViewerSettings settings = read_settings(file);                // read, never written by this
    const core::FileTree data = game_data(file);
    const double began = platform::now_seconds();
    const auto shot = take_shot(options, settings, data);
    if (!shot) {
        core::log_error("{}", shot.error());
        return 1;
    }
    if (!core::write_png(std::filesystem::path(options.file), shot->picture)) {
        core::log_error("{} cannot be written", options.file);
        return 1;
    }
    std::string passes;
    for (const auto &p : shot->times.passes) passes += std::format("  {} {:.2f}", p.name, p.gpu_ms);
    core::log_info("{}: {}x{} after {:.1f} s; card {:.2f} ms, processor {:.2f} ms, {} draws, {} triangles", options.file, shot->picture.width, shot->picture.height,
                   platform::now_seconds() - began, shot->times.gpu_ms, shot->times.cpu_ms, shot->times.draws, shot->times.triangles);
    if (!passes.empty()) core::log_info("passes, ms:{}", passes);
    return 0;
}

} // namespace app
