// What speed2.ini holds.
#pragma once
#include <string>
#include <vector>

#include "app/loader.h"
#include "app/sounds.h"
#include "platform/settings_file.h"
#include "platform/window.h"
#include "render/renderer.h"
#include "render/settings.h"

namespace app {

struct ViewerSettings {
    platform::WindowSetup window;
    render::CardApi api = render::CardApi::vulkan;      // how the card is talked to
    std::string card;                                   // a part of its name; empty: the best one
    int most_pictures = 0;                              // a second; 0: no limit
    float detail = 1;                                   // above 1: near models and small things farther out
    float field_of_view = 1;                            // times the tangent of the camera's half angle
    render::RenderSettings render;
    TrackWish track{11, world::Direction::forward};
    std::vector<std::string> grid;
    float mouse = 1;
    SoundSettings sound;
    float flying_speed = 15;                            // metres a second
};
ViewerSettings read_settings(platform::SettingsFile &file);
// What the viewer itself changes: the window, the track, the speed.
void keep_settings(platform::SettingsFile &file, const ViewerSettings &settings);

} // namespace app
