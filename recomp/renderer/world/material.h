// What a surface is made of. Each class is one small shader of the renderer; an importer that meets a surface outside this list reports
// an error, it does not pick the nearest.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/math.h"
#include "world/ids.h"

namespace world {

enum class MaterialClass : std::uint8_t {
    solid,                              // texture x vertex colour
    cutout,                             // the same, pixels with alpha below alpha_cut left out
    road,                               // solid, plus the sun's shine (SurfaceLight below)
    lit,                                // texture x the light on the instance x vertex colour
    paint,                              // lit, plus the reflection
    glass,                              // blended over what is behind, lit, plus the reflection
    blend_lerp,                         // see-through: over what is behind by alpha
    blend_add,                          // added to what is behind, by alpha; a wet road's has a shine_texture
    decal,                              // lies on another surface: blend_lerp with a layer, no depth written
    sky,                                // solid, behind everything, under all of the fog (Fog::amount), moves with the camera's position only as placed
};
inline constexpr int kMaterialClassCount = 10;

constexpr bool is_blended(MaterialClass c)
{
    return c == MaterialClass::glass || c == MaterialClass::blend_lerp || c == MaterialClass::blend_add || c == MaterialClass::decal;
}

// Pictures that are known only when an object is set up: an instance's look (world/instance.h) names the texture for each slot.
enum class TextureSlot : std::uint8_t {
    none,                               // the material's own texture
    skin,                               // a car's or a person's painted skin
    skin_second,
    dashboard,
    headlight_left,
    headlight_right,
    headlight_glass,
    brakelight_left,
    brakelight_right,
    brakelight_centre,
    reverselight_left,
    reverselight_right,
    reverselight_centre,
    tyre,
    tyre_blur,
    licence_plate,
    mirror,                             // what the rear-view mirror shows
    first_free,                         // the importer of a kind of object may number its own from here
};
inline constexpr int kTextureSlotCount = 64;

// A lit surface's answer to light, per vertex. n: the normal; l: each light's direction, towards the light; r: the direction from the
// camera to the vertex, mirrored in n.
//   light    = ambient + sum over the lights of its colour x (diffuse x max(n.l, 0) + specular x shine(r.l))
//   colour   = clamp(light x lerp(1, vertex colour, vertex_colour_mix), 0, 2)
//   shine(x) = strength x max(x, 0.1) ^ power (core::quick_power), the two numbers of `shine`, or of `gloss` where the texture's alpha
//              is a gloss map
//   gloss    = texture alpha, where it is a gloss map times clamp(lerp(gloss_low, gloss_high, shine of the first light), 0, 2)
// and in the pixel:
//   lit      = texture x colour
//   paint    = texture x colour + reflection x colour x gloss        (reflection alone, not x colour, if the alpha is no gloss map)
//   showroom = texture x colour + reflection x colour x its strength (reflects_evenly: whatever the gloss map says)
//   road     = (texture + shine texture x gloss) x vertex colour     (a road has no other light: its vertices carry it)
//   wet road = what is there + (texture + shine texture) x gloss x vertex colour       (blend_add with a shine texture: the shine of a road
//              that is see-through is a surface of its own over it, mostly black)
// A few things reflect though their vertices carry their light as a road's do (a fire engine by the road, some tyres): colour = vertex
// colour, gloss = texture alpha x the vertex's.
struct SurfaceLight {
    core::Vec3 diffuse{1, 1, 1};
    core::Vec3 specular{0, 0, 0};
    float shine_power = 1, shine_strength = 0;
    float gloss_power = 1, gloss_strength = 0;
    float gloss_low = 0, gloss_high = 1;
    float vertex_colour_mix = 1;
    // How strong the reflection is where there is no gloss map (tyres, lamps, windows):
    // lerp(reflection_low, reflection_high, 0.5 + 0.5 x (the mirrored direction . the camera's forward)).
    float reflection_low = 0, reflection_high = 0;
    bool in_vertices = false;           // paint and glass: the light is in the vertices already, none of the scene's is added
    bool reflects_evenly = false;       // a painted body too: in the menus the game leaves its gloss map alone
    friend bool operator==(const SurfaceLight &, const SurfaceLight &) = default;
};

// A picture that slides over its surface. The offset at a time t is speed x t; with `step` above 0 it moves once in that many seconds.
struct TextureScroll {
    core::Vec2 speed;                   // textures a second
    float step = 0;                     // seconds
};

struct Material {
    std::string name;                   // for the log: pack and texture
    MaterialClass kind = MaterialClass::solid;

    TextureId texture;                  // none: the vertex colour alone
    std::vector<TextureId> pictures;    // a picture that changes by the scene's clock: these, round and round, instead of `texture`, the first
    float pictures_per_second = 0;
    bool pictures_in_real_time = false; // by the clock that a pause does not stop instead
    int in_between = 1;                 // of `pictures`, how many there are for each of the data's: it comes first, the rest are mixed of it and the next
    TextureId shine_texture;            // road, and a wet road's blend_add: the shape of the shine
    TextureSlot slot = TextureSlot::none;               // not none: the instance's look replaces `texture`
    bool gloss_in_alpha = false;        // the texture's alpha is a gloss map, not see-through

    float alpha_cut = 0;                // pixels whose alpha (texture x vertex) is below it are left out; 0: none. Not only in cutout: lit
                                        // surfaces have holes too
    bool writes_depth = true;
    bool tests_depth = true;
    int layer = 0;                      // 1, 2: it lies on another surface and is drawn that many steps nearer to the camera (render::LayerStep)
    bool sorted = false;                // blended: drawn far to near with the others that are sorted; else in the order of `order`, and in the
                                        // world as a part of it: before the cars and the shadows
    int order = 0;                      // blended: lower first

    TextureScroll scroll;
    SurfaceLight light;                 // lit, paint, glass, road
};

} // namespace world
