#include <filesystem>
#include <fstream>

#include "app/camera_words.h"
#include "app/card_choice.h"
#include "app/options.h"
#include "app/test/parts.h"
#include "app/viewer_settings.h"
#include "app/words.h"
#include "core/testing.h"

using core::testing::near;

namespace {

void test_options()
{
    using Action = app::Options::Action;
    CHECK(app::read_options({}).action == Action::run && app::read_options({"--version"}).action == Action::version);
    CHECK(app::read_options({"--verison"}).action == Action::bad);
    CHECK(app::read_options({"--list", "--selftest"}).action == Action::bad);
    CHECK(app::read_options({"--selftest", "all"}).everything && !app::read_options({"--selftest"}).everything);
    const app::Options shot = app::read_options({"--shot", "11", "start", "a.png", "--card", "intel", "--size", "1280x720", "--after", "2.5", "--weather", "rain", "--backward"});
    CHECK(shot.action == Action::shot && shot.shot.track == 11 && shot.shot.camera == "start" && shot.shot.file == "a.png");
    CHECK(shot.shot.card == "intel" && shot.shot.width == 1280 && shot.shot.height == 720 && shot.shot.after == 2.5 && shot.shot.weather == "rain" && shot.shot.backward);
    const app::Options cars = app::read_options({"--shot", "11", "car,1,6", "a.png", "--cars", "F50,TAXI", "--checks", "--measure", "3", "--from", "45"});
    CHECK((cars.shot.cars == std::vector<std::string>{"F50", "TAXI"}) && cars.shot.checks && cars.shot.measure == 3 && cars.shot.from == 45 && !shot.shot.checks && shot.shot.from == 0 && app::is_camera_by_car(cars.shot.camera) && !app::is_camera_by_car("start"));
    // A place with a minus in front is a camera, not another word.
    CHECK(app::read_options({"--shot", "11", "-12,5,3,90,0", "a.png"}).shot.camera == "-12,5,3,90,0");
    for (const std::vector<std::string> &wrong : std::vector<std::vector<std::string>>{
             {"--shot", "11", "start"}, {"--shot", "x", "start", "a.png"}, {"--size", "1280"}, {"--size", "0x0"}, {"--card"}, {"--after", "-1"}, {"--from", "x"}, {"all"}}) {
        const app::Options o = app::read_options(wrong);
        CHECK(o.action == Action::bad && !o.complaint.empty());
    }
    CHECK(app::help_text().find("--shot") != std::string::npos);
}

void test_camera_words()
{
    world::TrackScene scene;
    world::CameraHint hint;
    hint.name = "Bridge";
    hint.camera.position = {7, 8, 9};
    scene.cameras = {hint, hint};
    scene.cameras[1].name = "Beach";
    scene.cameras[1].camera.position = {1, 1, 1};
    CHECK(app::read_camera(scene, "beach")->position.x == 1);
    CHECK(app::read_camera(scene, "0")->position.x == 7);
    CHECK(!app::read_camera(scene, "2") && !app::read_camera(scene, "tunnel") && !app::read_camera(scene, "1,2,3"));
    CHECK(app::read_camera(scene, "start").ok());
    const app::CameraPlace place{{-12.5f, 300.25f, 4}, 1.5f, -0.25f, 0};
    const auto back = app::read_camera(scene, app::write_camera(place));
    CHECK(back && near(back->position.x, -12.5) && near(back->position.y, 300.25) && near(back->heading, 1.5, 2e-3) && near(back->pitch, -0.25, 2e-3) && back->fov_y == 0);
}

void test_small_words()
{
    CHECK(app::same_word("Full Screen", "full screen") && app::holds_word("Intel(R) UHD Graphics 630", "intel") && !app::holds_word("a", "ab"));
    CHECK((app::split(" A, B;C ", " ,;") == std::vector<std::string>{"A", "B", "C"}) && app::split("", " ").empty());
    CHECK(*app::number_of("-1.5") == -1.5 && !app::number_of("1x") && !app::number_of("") && !app::number_of("nan"));
    CHECK(!app::number_of(" 1") && !app::number_of("+1") && !app::number_of("0x10") && !app::number_of("inf") && !app::number_of("1e999") && !app::number_of("1-2") && !app::number_of("-"));
    CHECK(*app::number_of("1e2") == 100 && *app::number_of(".5") == 0.5);
    std::vector<render::DeviceInfo> cards(2);
    cards[0].name = "NVIDIA GeForce RTX 3090";
    cards[1].name = "Intel(R) UHD Graphics 630";
    CHECK(app::full_card_name(cards, "INTEL") == cards[1].name && app::full_card_name(cards, "nvidia") == cards[0].name);
    CHECK(app::full_card_name(cards, "radeon") == "radeon" && app::full_card_name(cards, "").empty());
}

void test_settings()
{
    const std::filesystem::path file = std::filesystem::path(TEST_OUTPUT) / "viewer.ini";
    std::filesystem::remove(file);
    {
        platform::SettingsFile empty(file);
        app::ViewerSettings s = app::read_settings(empty);
        CHECK(s.window.mode == platform::WindowMode::borderless && s.track.number == 11 && s.grid.size() == 8 && s.render == render::RenderSettings());
        s.window.mode = platform::WindowMode::windowed;
        s.window.width = 1000;
        s.track = {43, world::Direction::backward};
        s.flying_speed = 30;
        app::keep_settings(empty, s);
        CHECK(empty.save());
    }
    platform::SettingsFile kept(file);
    const app::ViewerSettings s = app::read_settings(kept);
    CHECK(s.window.mode == platform::WindowMode::windowed && s.window.width == 1000 && s.track.number == 43 && s.track.direction == world::Direction::backward);
    CHECK(s.flying_speed == 30 && !kept.changed());
    kept.set("Video", "shadows", "low");
    kept.set("Video", "anisotropy", 99);
    kept.set("Video", "bloom", "much");
    const app::ViewerSettings odd = app::read_settings(kept);
    CHECK(odd.render.shadows == render::Quality::low && odd.render.anisotropy == 16 && odd.render.bloom == 0);
}

} // namespace

void test_words()
{
    test_options();
    test_camera_words();
    test_small_words();
    test_settings();
}
