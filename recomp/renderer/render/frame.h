// One world step as the renderer sees it. Everything that moves is given twice, as it was at the step before and as it is now, so that
// any number of pictures can be drawn between two steps (Renderer::draw).
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/flags.h"
#include "core/geometry.h"
#include "core/math.h"
#include "world/camera.h"
#include "world/environment.h"
#include "world/ids.h"
#include "world/instance.h"

namespace render {

using SceneryId = core::Handle<struct SceneryTag>;                     // Renderer::add_scenery

struct Rect {
    core::Vec2 low;
    core::Vec2 high;
    friend constexpr bool operator==(Rect, Rect) = default;
};

enum class ViewKind : std::uint8_t {
    main,
    player_two,
    mirror,                             // drawn into a picture that materials with TextureSlot::mirror show
    reflection_face,                    // one of six round a car: the scenery and the sky that paint and glass reflect
};

// The six faces are the car's own directions; a renderer may draw one of them a picture and keep the others.
// A face's camera has the car's z for its up; `up` has the car's back up, `down` its front: the edges of the six then meet as a cube's do.
enum class ReflectionFace : std::uint8_t { forward, right, back, left, up, down };

struct VisibleInstance {
    std::uint32_t index = 0;            // in the scenery as it was uploaded, or in Frame::instances
    std::uint32_t lod = 0;              // of its model
};

// What was in the picture a step before stays in it for a while, more so toward its edges: a boost.
struct Trail {
    world::TextureRef mask;             // its alpha over a quarter of the view, from the outer corner to the middle; empty: no trail
    float edge = 0, middle = 0;         // how much of the picture a step before is kept there, 0..1
    bool on() const { return mask.valid() && (edge > 0 || middle > 0); }
};

// How much nearer to the camera a layer's depth is than its place (world::Material::layer): depth * (1 + part) + flat, depth 1 at the near
// plane and 0 far away. As it stands: the game's race.
struct LayerStep {
    float part = 0.0019474f;
    float flat = 5.7221e-6f;
    int least = 0;                      // the layer of all that is see-through and has none of its own
};

struct View {
    ViewKind kind = ViewKind::main;
    ReflectionFace face = ReflectionFace::forward;
    std::uint8_t player = 0;            // reflection_face: whose
    world::Camera previous;
    world::Camera current;
    bool cut = false;                   // the camera jumped: only `current` counts, nothing is blurred from picture to picture; a player's: all
                                        // of the step's pictures are of its end
    Rect place{{0, 0}, {1, 1}};         // of the window, 0..1 (main, player_two; one over the other: Camera::share); the others have pictures of
                                        // their own
    bool mirrored = false;              // left and right swapped (the mirror)
    float stretch = 1;                  // how much wider than their own shape things are shown: the game's picture is not made of squares
    LayerStep layer;
    int picture_width = 0;              // mirror: of its picture, pixels, as large as it is shown; 0: the renderer's choice
    int picture_height = 0;
    float lines = 0;                    // how many of the game's own picture this view has: TextureFilter::own goes by them; 0: as its picture

    std::vector<VisibleInstance> scenery;
    std::vector<VisibleInstance> instances;
    bool draws_sky = true;              // the sky is one of `instances`: its material is of MaterialClass::sky
    bool draws_effects = true;          // particles, world triangles, sun
    world::Fog fog;                     // amount 0: none (mirror, faces)
    Trail trail;                        // main, player_two
    float shift = 0;                    // the picture moved to the side, in its halves (two showrooms side by side)
    float previous_grey = 0;            // main, player_two: 0..1, the world's colours turned to grey
    float grey = 0;
    float farthest = 0;                 // metres ahead: what lies wholly beyond is not drawn, the sky apart; 0: all is
    std::uint32_t light = world::kNone; // Frame::light_rigs: for the road's shine, lit scenery and instances without a light of their own
};

enum class Blend : std::uint8_t {
    lerp,
    add,
    take,                               // its colour off what lies behind (squares of the screen only: a movie's colour planes)
};

// Which views show it: a bit each, by ViewKind.
inline constexpr std::uint8_t kEveryView = 0xff;
constexpr std::uint8_t only_in(ViewKind kind) { return static_cast<std::uint8_t>(1u << static_cast<unsigned>(kind)); }

// Smoke, sparks, dust, rain, flares: squares of a picture, moved by the game.
struct Particle {
    core::Vec3 previous_position;
    core::Vec3 position;
    core::Vec2 previous_size;           // metres, the whole width and height
    core::Vec2 size;
    float previous_angle = 0;           // radians, in the picture's plane
    float angle = 0;
    core::Vec4 previous_colour;         // rgb 0..2, a 0..1; what is added may have an a up to 2
    core::Vec4 colour;
    Rect previous_uv{{0, 0}, {1, 1}};   // its cell of a sheet: between two steps the one melts into the other
    Rect uv{{0, 0}, {1, 1}};
    core::Vec3 along;                   // not zero: the height lies along this direction of the world (rain, sparks), the width faces the
                                        // camera; zero: the whole square faces it
    float soft = 1;                     // 0..1, times its batch's soft_depth: a spark is cut where a cloud fades
};

struct ParticleBatch {
    world::TextureRef texture;
    Blend blend = Blend::lerp;
    float alpha_cut = 0;                // above 0: it is there whole where picture and colour have more alpha than that, elsewhere not at all;
                                        // one that is tested by depth hides what is behind it, as a car does, and no shadow falls on it
    float soft_depth = 0;               // metres over which it fades where it meets a surface; 0: it is cut there
    float depth_bias = 0;               // metres towards the camera
    bool tests_depth = true;
    bool fogged = true;
    int order = 0;                      // among the see-through things of the picture: lower first; equal ones far to near
    bool around_clouds = false;         // lamps' glows: each lies before or behind the whole of a cloud of the same order (a batch that
                                        // covers), by the cloud's middle. So the game sorts them, and the cloud stays one draw
    std::uint8_t views = kEveryView;
    std::vector<Particle> particles;
};

// Triangles the game makes itself, in the world: skid marks, lightning, the ribbon of a siren's light.
struct WorldVertex {
    core::Vec3 previous_position;
    core::Vec3 position;
    core::Vec4 colour{1, 1, 1, 1};      // rgb 0..2, a 0..1; what is added may have an a up to 2
    core::Vec2 uv;
};
struct WorldTriangles {
    world::TextureRef texture;          // empty: the colour alone
    Blend blend = Blend::lerp;
    float depth_bias = 0;
    int layer = 0;                      // world::Material::layer
    bool fogged = true;
    bool solid = false;                 // it hides what is behind it, as a car does: drawn with the cars, no shadow falls on it
    int order = 0;                      // below 0: it lies on the ground with the world's own see-through things, under cars and shadows
    std::uint8_t views = kEveryView;
    std::vector<WorldVertex> vertices;
    std::vector<std::uint32_t> indices;
};

// A lamp near an object that stands in a tunnel.
struct ShadowLamp {
    core::Vec3 position;
    float part = 1;                     // of its light, 0..1: less as it comes into the object's set or leaves it
    core::Vec4 ends{0, 0, 0, 1};        // none of its shadow where dot(xyz, place) > w: past the roof's edge the day outshines it
};

// The shadow of one object, cast by its instances that have `casts_shadow`: seen from `light`, laid over what lies behind it within
// `reach` and faces the light, and tested by depth. It falls on the world, on no car. One box each: the cost of a car's shadow is the
// pixels under it, never a loop over cars. Glass casts a fainter one, and light comes through holes.
struct Shadow {
    std::uint64_t owner = 0;            // Instance::owner of the casters
    core::Affine previous;              // the object's place
    core::Affine current;
    core::Aabb bounds;                  // of the casters, in the object's space
    core::Vec3 light;                   // the point it falls away from
    float strength = 0.5f;              // 1: black
    float reach = 10;                   // metres past the object's middle, along the ray: it fades from two fifths of that on, and ends there
    bool softens = true;                // its edge blurs away from the object
    // The lamps over it. All their shadows are laid at once: a place is darker by the light the object takes from it over all it has.
    std::array<ShadowLamp, 4> lamps;
    std::uint32_t lamp_count = 0;
    float roofed = 0;                   // 0..1: how much there is of the lamps' shadows
    std::uint8_t views = kEveryView;    // the ones it is laid in
};

// A car's side mirror, which shades the car it hangs on: a small shadow from the same light as the car's own (the Shadow of the same owner),
// read by the paint itself (shaders/side_mirrors_vert.glsl), in those of the players' views that show the mirror. Drawn at
// RenderSettings::shadows' highest quality; two a car at most.
struct SideMirror {
    std::uint32_t instance = world::kNone;              // of Frame::instances: it takes no such shadow, all else of its owner does
    core::Aabb bounds;                  // in its model's space
};

// A picture laid on the ground under an object, as dark as its alpha says: the soft shade a car has under it at any light. It lies on
// what is within the box, but on no car.
struct GroundShade {
    core::Affine previous;
    core::Affine current;
    core::Aabb box;                     // in the object's space. The picture's u goes along x, its v along y; z: a little above and below
                                        // the ground, it fades at both ends
    world::TextureRef texture;
    float strength = 1;                 // times the picture's alpha
    std::uint8_t views = kEveryView;
};

// The sun's place and layers for this step. The renderer hides it behind what stands before it.
struct SunPicture {
    core::Vec3 position;                // it does not move between two steps
    float strength = 1;                 // of all the layers: 0 in fog or a tunnel
    core::Vec2 spot{1.0f / 24, 4.0f / 111};             // world::Sun's
    std::vector<world::SunLayer> layers;
    world::LibraryId library;           // of the layers' textures
};

// Menus, HUD, letters, movies. In window units: pixels of the window, the origin at its top left, y down. The game's screens are laid out
// in units of their own; the program turns those into these.
struct QuadCorner {
    core::Vec2 position;
    core::Vec2 uv;                      // times q
    core::Vec4 colour{1, 1, 1, 1};      // rgb 0..2, a 0..1
    float q = 1;                        // 1 over the distance where the square lies away from the eye (the track's map)
};
struct Quad {
    std::uint64_t owner = 0;            // the thing on the screen it belongs to; the same in the next step
    std::array<QuadCorner, 4> previous; // top left, top right, bottom left, bottom right
    std::array<QuadCorner, 4> current;
    world::TextureRef texture;          // empty: the colour alone
    Blend blend = Blend::lerp;
    float alpha_cut = 0;                // as ParticleBatch::alpha_cut
    bool smooth = true;                 // false: nearest pixel
    bool repeats = false;               // the picture outside 0..1
    Rect cell;                          // of the picture: nothing past it is taken in (a letter on a sheet of them); without a size: all of it
    std::uint16_t clip = 0;             // Frame::clips
    world::TextureRef mask;             // its alpha is how much of the quad is there; empty: all of it
    Rect mask_place;                    // in window units: where the mask lies, from its picture's top left to its bottom right
};

// A photograph's look over the finished world (photo.frag has the lists by number).
struct Photo {
    int look = 0;                       // 1..15: a film or a filter
    int effect = 0;                     // 1 grain, 2 letterbox, 3 aberration, 4 VHS, 6 light leak
    int date = 0;                       // for the tape's display: day + 32 month + 512 (year - 2000)
    int minutes = 0;                    // since midnight
    bool on() const { return look > 0 || effect > 0; }
};

struct ScreenEffects {
    core::Vec3 tint{1, 1, 1};           // times the finished world picture (under the quads)
    bool blur_world = false;            // a soft world behind a menu
    Photo photo;                        // of the first player's view
    float chrome = 0;                   // 0..1: how much of its glossy paint a car hides under what it reflects
};

struct Frame {
    double previous_seconds = 0;        // a clock that never stands still: how long a step lasts
    double seconds = 0;
    double real_seconds = 0;            // the clock of those pictures in turn that a pause does not stop (some water)
    double previous_scene_seconds = 0;  // the scene's: scrolling textures, flags, windmills. It stands when the game is paused
    double scene_seconds = 0;
    double animation_step = 0;          // flags, windmills and pictures in turn go in steps of so many seconds; 0: smoothly, as all that scrolls does anyway

    SceneryId scenery;                  // none: no track (menus)
    world::TextureRef surroundings;     // what paint reflects instead of the reflection faces (a showroom): a round picture, as seen from the
                                        // camera, left and right swapped; it is there as far as its alpha says
    std::vector<View> views;            // drawn in this order, the ones with pictures of their own first
    std::vector<world::Instance> instances;                            // all that move, for all views
    std::vector<world::LightRig> light_rigs;
    std::vector<world::InstanceLook> looks;
    std::vector<world::BonePose> bones;
    std::vector<Shadow> shadows;
    std::vector<SideMirror> side_mirrors;
    std::vector<GroundShade> ground_shades;

    std::vector<ParticleBatch> particles;
    std::vector<WorldTriangles> world_triangles;
    SunPicture sun;
    ScreenEffects effects;

    std::vector<Rect> clips{Rect{{0, 0}, {1e9f, 1e9f}}};               // window units; the first is the whole window
    std::vector<Quad> quads;            // in the order drawn, over everything
    std::vector<Quad> back_quads;       // behind everything of the players' views: a menu's wall behind its car
    std::vector<Quad> round_quads;      // over everything of the players' views but their cars: a menu's grid that a tall car reaches up to
};

} // namespace render
