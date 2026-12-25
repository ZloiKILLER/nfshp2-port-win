#include "app/viewer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/camera_words.h"
#include "app/card_choice.h"
#include "app/picture_meter.h"
#include "app/program_files.h"
#include "app/sounds.h"
#include "app/stage.h"
#include "app/step_clock.h"
#include "app/version.h"
#include "app/viewer_settings.h"
#include "core/log.h"
#include "import/tracks.h"
#include "platform/clock.h"
#include "platform/console.h"
#include "platform/crash_note.h"
#include "platform/message_box.h"
#include "platform/window.h"

namespace app {
namespace {

constexpr double kIdle = 0.015;                         // seconds between two looks at the messages while nothing is drawn

class Viewer {
public:
    Viewer() : file_(program_file("speed2.ini")), settings_(read_settings(file_)), data_(game_data(file_)), tracks_(disc::list_tracks(data_)) {}

    int run()
    {
        if (tracks_.empty()) return stop("No tracks were found in\n" + data_.root().string() + "\n\nThe game's data folder belongs beside the program.");
        if (std::none_of(tracks_.begin(), tracks_.end(), [&](const disc::TrackInfo &t) { return t.number == settings_.track.number; })) settings_.track.number = tracks_.front().number;
        settings_.window.title = kName;
        auto window = platform::Window::create(settings_.window);
        if (!window) return stop("The window could not be made: " + window.error());
        window_ = std::move(*window);
        input_ = window_->make_input();
        mode_ = settings_.window.mode;
        if (const std::string trouble = make_stage(); !trouble.empty()) return stop("The picture could not be set up:\n" + trouble);
        if (auto sounds = Sounds::create(settings_.sound, data_)) sounds_ = std::move(*sounds);
        else core::log_warning("no sound: {}", sounds.error());
        if (file_.save()) core::log_info("settings: speed2.ini");
        hold_mouse(mode_ == platform::WindowMode::borderless && window_->focused());

        double before = platform::now_seconds();
        while (!ends_) {
            const double now = platform::now_seconds();
            look_at_window();
            act(read_wishes(input_->poll(), looks_, settings_.mouse));
            move_world(now - before);
            before = now;
            if (!draw()) return stop("The graphics card stopped answering, more than once.\nspeed2.log beside the program says more.");
            wait_for_next(now);
        }
        keep();
        return 0;
    }

private:
    int stop(const std::string &why)
    {
        core::log_error("{}", why);
        hold_mouse(false);
        sounds_.reset();
        stage_.reset();                                 // a window that covers the screen would cover the message
        input_.reset();
        window_.reset();
        platform::show_message(kName, why);
        return 1;
    }

    // Empty: it is there.
    std::string make_stage()
    {
        if (sounds_) sounds_->set_track(nullptr);
        stage_.reset();
        render::RendererSetup setup;
        setup.window = window_->native();
        setup.width = window_->width();
        setup.height = window_->height();
        setup.api = settings_.api;
        setup.gpu = find_card(settings_.card, setup.api);
        setup.settings = settings_.render;
        setup.cache_folder = program_file("cache");
        auto stage = Stage::create(setup, data_, settings_.grid);
        if (!stage) return stage.error();
        stage_ = std::move(*stage);
        card_ = stage_->renderer().device().name;
        core::log_info("card: {}", card_);
        ask_for_track();
        return {};
    }

    void ask_for_track()
    {
        stage_->loader().ask(settings_.track);
        news_.clear();
        changed_ = true;
    }

    void look_at_window()
    {
        const platform::WindowEvents events = window_->poll();
        if (events.close_asked) ends_ = true;
        if (events.resized) {
            stage_->renderer().resize(window_->width(), window_->height());
            if (mode_ == platform::WindowMode::windowed && window_->width() > 0) {
                settings_.window.width = window_->width();
                settings_.window.height = window_->height();
            }
            changed_ = true;
        }
        if (events.monitor_changed) settings_.window.monitor = window_->monitor().name;
        // In a window a click takes the mouse; a full screen has nothing else to click on.
        if (events.focus_changed) {
            hold_mouse(window_->focused() && mode_ == platform::WindowMode::borderless);
            if (sounds_) sounds_->silence(!window_->focused());
        }
    }

    void hold_mouse(bool on)
    {
        if (on == looks_ || !window_) return;
        looks_ = on;
        window_->hold_pointer(on);
        window_->show_pointer(!on);
    }

    // What is not the world's business, at once; the rest waits for its next step.
    void act(const Wishes &w)
    {
        if (w.escape) {
            if (looks_) hold_mouse(false);
            else ends_ = true;
        }
        if (w.click && !looks_) hold_mouse(true);
        if (w.help) help_ = !help_;
        if (w.window_mode) {
            mode_ = mode_ == platform::WindowMode::windowed ? platform::WindowMode::borderless : platform::WindowMode::windowed;
            settings_.window.mode = mode_;
            window_->set_mode(mode_);
        }
        if (w.track) next_track(w.track);
        if (w.other_direction) {
            settings_.track.direction = settings_.track.direction == world::Direction::forward ? world::Direction::backward : world::Direction::forward;
            ask_for_track();
        }
        if (w.next_music && sounds_) tell(sounds_->next_music());
        if (w.no_music && sounds_) sounds_->stop_music();
        if (w.keep_picture) keep_picture_ = true;
        waiting_.add(w);
    }

    void tell(const std::string &news)
    {
        news_ = news;
        news_until_ = platform::now_seconds() + 8;
    }

    void next_track(int by)
    {
        const auto count = static_cast<int>(tracks_.size());
        int at = 0;
        for (int i = 0; i < count; ++i)
            if (tracks_[static_cast<std::size_t>(i)].number == settings_.track.number) at = i;
        settings_.track.number = tracks_[static_cast<std::size_t>(((at + by) % count + count) % count)].number;
        ask_for_track();
    }

    void move_world(double seconds)
    {
        const Stage::Arrived arrived = stage_->take_news();
        if (arrived.track) {
            if (sounds_) sounds_->set_track(stage_->world().track());
            if (back_to_) stage_->world().put_camera(*std::exchange(back_to_, std::nullopt));
            if (!speed_set_) stage_->world().set_flying_speed(settings_.flying_speed);
            speed_set_ = true;
            shown_track_ = settings_.track;
            window_->set_title(std::format("{} - {}", kName, track_title()));
            file_.set("Track", "number", settings_.track.number);
            file_.save();
        }
        if (!arrived.troubles.empty()) {
            tell(arrived.troubles.back());
            for (const std::string &t : arrived.troubles) core::log_error("{}", t);
        }

        const int steps = clock_.advance(seconds);
        for (int i = 0; i < steps; ++i) stage_->world().step(waiting_.part(i, steps), kStepSeconds);
        if (steps > 0) waiting_ = {};
        if (steps > 0 && sounds_) sounds_->step(stage_->world(), steps * kStepSeconds);
        if (steps == 0 && !changed_) return;
        changed_ = false;
        const int width = window_->width(), height = window_->height();
        if (width <= 0 || height <= 0) return;
        const PictureRules rules = picture_rules(settings_, width, height);
        const OverlayText text = overlay();
        if (const auto done = stage_->submit(rules, width, height, &text); !done && done.error() != last_error_) {
            last_error_ = done.error();                 // once, not sixty times a second
            core::log_error("{}", last_error_);
        }
    }

    std::string track_title() const
    {
        const StagedTrack *track = stage_->world().track();
        if (!track) return "no track yet";
        return std::format("track {}{}{}{}", track->scene.number, track->scene.name.empty() ? "" : " ", track->scene.name,
                           track->scene.direction == world::Direction::backward ? ", the other way" : "");
    }

    OverlayText overlay()
    {
        OverlayText text;
        text.card = std::format("{}   {:.0f} pictures a second   card {:.2f} ms", card_, meter_.pictures_a_second(), meter_.gpu_ms());
        const ViewerWorld &world = stage_->world();
        text.track = track_title();
        if (world.track()) text.track += std::format("   weather: {}", weather_name(world.weather_choice()));
        if (!world.car_looked_at().empty()) text.track += "   car: " + world.car_looked_at();
        if (const std::string doing = stage_->loader().doing(); !doing.empty()) text.news = "loading " + doing;
        else if (platform::now_seconds() < news_until_) text.news = news_;
        else if (!world.hint().empty()) text.news = world.hint();
        else if (platform::now_seconds() - started_ < 12 && !help_) text.news = "F1: the keys";
        text.help = help_;
        return text;
    }

    // False: the card is lost for good.
    bool draw()
    {
        const render::DrawResult drawn = stage_->renderer().draw(clock_.fraction());
        idle_ = drawn == render::DrawResult::skipped;
        if (drawn == render::DrawResult::drawn) {
            const render::FrameTimes times = stage_->renderer().times();
            meter_.add(platform::now_seconds(), times.gpu_ms, times.cpu_ms);
            if (std::exchange(keep_picture_, false)) keep_picture();
        }
        if (drawn != render::DrawResult::lost) return true;

        const double now = platform::now_seconds();
        core::log_warning("the card was lost, starting it again");
        if (now - lost_at_ < 60 && ++times_lost_ > 2) return false;
        if (now - lost_at_ >= 60) times_lost_ = 1;
        lost_at_ = now;
        if (stage_->world().track()) back_to_ = stage_->world().camera().current();
        const std::string trouble = make_stage();
        if (!trouble.empty()) core::log_error("{}", trouble);
        return trouble.empty();
    }

    void keep_picture()
    {
        auto picture = stage_->renderer().read_picture();
        if (!picture) {
            core::log_error("no picture: {}", picture.error());
            return;
        }
        const auto folder = program_file("pictures");
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        const auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
        const auto file = folder / std::format("track{}-{:%Y%m%d-%H%M%S}.png", shown_track_.number, now);
        core::log_info("picture {}: --shot {} {} FILE.png{}", file.filename().string(), shown_track_.number, write_camera(stage_->world().camera().current()),
                       shown_track_.direction == world::Direction::backward ? " --backward" : "");
        stage_->jobs().post([file, kept = std::make_shared<core::Image>(std::move(*picture))] {
            if (!core::write_png(file, *kept)) core::log_error("{} cannot be written", file.string());
        });
    }

    void wait_for_next(double began)
    {
        if (idle_ || window_->width() <= 0) platform::sleep_until(began + kIdle);
        else if (settings_.most_pictures > 0) {
            next_picture_ = std::max(next_picture_ + 1.0 / settings_.most_pictures, began);     // an even beat; a late one starts it anew
            platform::sleep_until(next_picture_);
        }
    }

    void keep()
    {
        settings_.flying_speed = stage_->world().camera().speed();
        keep_settings(file_, settings_);
        file_.save();
    }

    platform::SettingsFile file_;
    ViewerSettings settings_;
    core::FileTree data_;
    std::vector<disc::TrackInfo> tracks_;

    std::unique_ptr<platform::Window> window_;
    std::unique_ptr<platform::Input> input_;
    std::unique_ptr<Stage> stage_;                      // ends before the window it draws in
    std::unique_ptr<Sounds> sounds_;                    // ends before the track it plays; none: no device
    platform::WindowMode mode_ = platform::WindowMode::windowed;
    std::string card_;

    StepClock clock_;
    PictureMeter meter_;
    Wishes waiting_;                                    // for the world's next step
    std::optional<CameraPlace> back_to_;                // after the card was lost
    TrackWish shown_track_;
    std::string news_, last_error_;
    double news_until_ = 0, started_ = platform::now_seconds(), next_picture_ = 0, lost_at_ = -1000;
    int times_lost_ = 0;
    bool ends_ = false, looks_ = false, help_ = false, keep_picture_ = false, idle_ = false, changed_ = true, speed_set_ = false;
};

} // namespace

int run_viewer()
{
    platform::close_own_console();
    core::open_log(program_file("speed2.log"));
    core::log_info("{} {}", kName, kVersion);
    platform::write_crash_notes({program_file("speed2_crash.txt"), std::format("{} {}", kName, kVersion)});
    platform::tell_player_of_crash(true);
    return Viewer().run();
}

} // namespace app
