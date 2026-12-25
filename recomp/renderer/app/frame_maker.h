// Turns the viewer's world into what the renderer draws in one world step.
#pragma once
#include "app/falling.h"
#include "app/viewer_settings.h"
#include "app/viewer_world.h"
#include "render/frame.h"

namespace app {

struct PictureRules {
    float aspect = 16.0f / 9.0f;
    float lod_scale = 1;
    bool reflections = true;
    float far_distance = 10000;                         // metres
    float wider = 1;                                    // the player's field of view: times the tangent of the camera's half angle
};
PictureRules picture_rules(const ViewerSettings &settings, int width, int height);

// Everything but the quads, which are cleared. `frame` is used again and again: its lists keep their room.
void make_frame(const ViewerWorld &world, const PictureRules &rules, const FallingLook &falling, render::Frame &frame);

} // namespace app
