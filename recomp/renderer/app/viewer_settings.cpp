#include "app/viewer_settings.h"

#include <algorithm>

#include "app/card_choice.h"
#include "app/words.h"

namespace app {
namespace {

using platform::SettingsFile;

render::Quality quality(SettingsFile &file, const char *name, render::Quality otherwise)
{
    static constexpr const char *kNames[] = {"Off", "Low", "Medium", "High"};
    const std::string word = file.text("Video", name, kNames[static_cast<int>(otherwise)]);
    for (int i = 0; i < 4; ++i)
        if (same_word(word, kNames[i])) return static_cast<render::Quality>(i);
    return otherwise;
}

float part(SettingsFile &file, const char *name, float otherwise, float low, float high, const char *section = "Video")
{
    return std::clamp(static_cast<float>(file.number(section, name, otherwise)), low, high);
}

render::RenderSettings read_render(SettingsFile &file)
{
    render::RenderSettings r;
    r.vsync = file.flag("Video", "vsync", r.vsync);
    r.resolution_scale = part(file, "resolution scale", r.resolution_scale, 0.25f, 2);
    if (same_word(file.text("Video", "antialiasing", ""), "taa")) r.antialiasing = render::Antialiasing::taa;
    else r.antialiasing = file.flag("Video", "antialiasing", true) ? render::Antialiasing::smaa : render::Antialiasing::off;
    r.sharpness = part(file, "sharpness", r.sharpness, 0, 1);
    r.anisotropy = std::clamp(file.whole("Video", "anisotropy", r.anisotropy), 1, 16);
    r.ambient_occlusion = quality(file, "ambient occlusion", r.ambient_occlusion);
    r.shadows = quality(file, "shadows", r.shadows);
    r.reflections = quality(file, "reflections", r.reflections);
    r.particles = quality(file, "particles", r.particles);
    r.bloom = part(file, "bloom", r.bloom, 0, 2);
    r.brightness = part(file, "brightness", r.brightness, -1, 1);
    r.contrast = part(file, "contrast", r.contrast, 0, 3);
    r.gamma = part(file, "gamma", r.gamma, 0.3f, 3);
    r.saturation = part(file, "saturation", r.saturation, 0, 3);
    r.hdr = file.flag("Video", "hdr", r.hdr);
    r.hdr_paper_white = part(file, "hdr paper white", r.hdr_paper_white, 80, 1000);
    r.hdr_peak = part(file, "hdr peak", r.hdr_peak, 200, 10000);
    return r;
}

} // namespace

ViewerSettings read_settings(SettingsFile &file)
{
    ViewerSettings s;
    s.window.mode = same_word(file.text("Window", "mode", "full screen"), "window") ? platform::WindowMode::windowed : platform::WindowMode::borderless;
    s.window.width = std::clamp(file.whole("Window", "width", 1600), 320, 16384);
    s.window.height = std::clamp(file.whole("Window", "height", 900), 200, 16384);
    s.window.monitor = file.text("Window", "monitor", "");
    s.api = renderer_called(file.text("Video", "renderer", name_of(s.api))).value_or(s.api);
    s.card = file.text("Video", "card", "");
    s.most_pictures = std::clamp(file.whole("Video", "most pictures a second", 0), 0, 1000);
    s.detail = part(file, "detail", 1, 0.25f, 8);
    s.field_of_view = part(file, "field of view", 1, 0.5f, 2);
    s.render = read_render(file);
    s.track.number = file.whole("Track", "number", s.track.number);
    s.track.direction = same_word(file.text("Track", "direction", "forward"), "backward") ? world::Direction::backward : world::Direction::forward;
    s.grid = split(file.text("Cars", "grid", "MCLAREN DIABLO F50 MURCIELAGO BMWZ8 CORVETTE VIPERGTS ELISE"), " ,;");
    s.sound.volume = part(file, "volume", s.sound.volume, 0, 1, "Sound");
    s.sound.surroundings = part(file, "surroundings", s.sound.surroundings, 0, 1, "Sound");
    s.sound.music = part(file, "music", s.sound.music, 0, 1, "Sound");
    s.mouse = std::clamp(static_cast<float>(file.number("Camera", "mouse", 1)), 0.05f, 20.0f);
    s.flying_speed = std::clamp(static_cast<float>(file.number("Camera", "speed", 15)), 0.5f, 400.0f);
    return s;
}

void keep_settings(SettingsFile &file, const ViewerSettings &s)
{
    file.set("Window", "mode", s.window.mode == platform::WindowMode::windowed ? "window" : "full screen");
    file.set("Window", "width", s.window.width);
    file.set("Window", "height", s.window.height);
    file.set("Window", "monitor", s.window.monitor);
    file.set("Track", "number", s.track.number);
    file.set("Track", "direction", s.track.direction == world::Direction::backward ? "backward" : "forward");
    file.set("Camera", "speed", static_cast<double>(s.flying_speed));
}

} // namespace app
