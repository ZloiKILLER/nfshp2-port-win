// What was written after the program's name.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "render/renderer.h"

namespace app {

struct ShotOptions {
    int track = 0;
    bool backward = false;                              // the track driven the other way
    int from = 0;                                       // the track shown before it, as when the player goes from one to the next; 0: none
    std::string camera;                                 // see help_text
    std::string file;
    std::string card;                                   // empty: the best one
    std::optional<render::CardApi> api;                 // none: the settings' own
    int width = 1920, height = 1080;
    std::string weather;                                // a name of weather_rules.h's, or its number; empty: the track's own
    double after = 0;                                   // seconds the world has gone, with two cars driving; 0: all stand
    std::vector<std::string> cars;                      // on the start grid; none: the settings' own
    double measure = 0;                                 // seconds the same picture is drawn again and again; the times told are the middle ones
    bool checks = false;                                // the system's own checks of how the card is talked to; their complaints fail the picture
};

struct Options {
    enum class Action { run, version, help, list, selftest, shot, bad };
    Action action = Action::run;
    std::string complaint;                              // bad: why
    ShotOptions shot;
    bool everything = false;                            // selftest: all tracks and cars
};

Options read_options(const std::vector<std::string> &words);
std::string help_text();

} // namespace app
