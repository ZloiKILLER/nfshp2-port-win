// A view's camera at one moment, and what the shaders are told of it. Everything is about the eye: the camera stands at 0.
#pragma once
#include "render/frame.h"
#include "render/records.h"
#include "render/card/memory.h"

namespace render {

struct Axes {
    Vec3 right{1, 0, 0}, down{0, 1, 0}, ahead{0, 0, 1};
};

struct ViewMath {
    world::Camera camera;
    Axes axes;
    Mat4 to_clip;                       // of a place given from the eye
    float tan_x = 1, tan_y = 1;         // half angles; tan_x below 0: left and right swapped
    Vec2 shift;                         // to the side and down, in the picture's halves
    Vec4 depth_line;                    // 1 / ahead = depth * x + y; depth = 1 / ahead * z + w
    LayerStep layer;
    float farthest = 0;                 // View::farthest
    float lines = 0;                    // View::lines
    Vec3 looks;                         // of joined pictures (joined.h): how many pixels this one is off its pixels' middles, and its number; z 0: it is seen alone
};

// What paint and glass look into, and by what: a showroom's round picture, by the triangles' corners; the cube of a race, by the corners or
// by each pixel (shaders/around.glsl).
enum class LooksBy : std::uint8_t { round_picture, corner, pixel };
struct AroundAxes {
    LooksBy by = LooksBy::round_picture;
    Axes camera;                        // a place in the round picture goes by these
    Axes in_cube;                       // the same ones as the cube has them
};

// aspect: the picture's width over its height, as it is shown.
ViewMath math_of(const View &view, float fraction, float aspect);
ViewMath with_near(const ViewMath &from, float near_distance);             // the cockpit's: the same picture, nearer things in it
ViewMath shifted(const ViewMath &from, Vec2 by);                            // the whole picture that much farther to the side and down
// Which numbers, times (a pixel's place across and down the picture, its depth, 1), are how far the place it shows lies along `v`, `from`
// being the eye's own, over the distance ahead. That one over the distance: `depth_line`.
Vec4 row_along(const ViewMath &m, Extent picture, Vec3 v, Vec3 from);
ViewMath math_of_face(const View &view, bool latest_only, float fraction);  // a face of the cube round a car, turned as the cube wants it
std::uint32_t cube_layer(ReflectionFace face);
core::Affine car_axes(ReflectionFace face, const world::Camera &camera);   // the car's own, out of a face's camera

ViewData view_data(const ViewMath &m, const world::Fog &fog, Extent picture, float fraction, double seconds, const AroundAxes &around);
CullView cull_view(const ViewMath &m, Extent picture, std::uint32_t pyramid_levels);

} // namespace render
