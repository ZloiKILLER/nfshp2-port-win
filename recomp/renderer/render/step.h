// A submitted frame made ready to be drawn any number of times: what each view may show, sorted into draws, lies in memory the card
// reads; what moves waits to be placed between the two moments.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/jobs.h"
#include "render/frame.h"
#include "render/records.h"
#include "render/stock.h"
#include "render/card/frame.h"

namespace render {

struct Mover {                          // a thing placed anew for each picture
    core::Affine previous, current;
    float previous_spin = 0, current_spin = 0;
    const world::RigidMotion *motion = nullptr;         // of a library the step holds
    std::uint32_t motion_frames = 0;                    // how many of them there are in a round
    float motion_seconds = -1, ahead_seconds = 0;       // world::Instance's
    bool faces_camera = false;
    Vec4 tint{1, 1, 1, 1};
};

struct MovedMesh {                      // all of a mover's mesh, for its way since the picture before: render/joined.h
    std::uint32_t mover = 0;
    std::uint32_t vertex_chunk = 0, index_chunk = 0;    // kSkinnedVertices, as a bucket's
    std::uint32_t first_index = 0, index_count = 0;
    std::int32_t first_vertex = 0;
    bool cockpit = false, scenery = false;              // scenery: a windmill, a cone; it may stand still
};

struct SkinnedMesh {                    // a person or a flag: its vertices are made anew for each picture
    std::shared_ptr<const StockLibrary> library;
    std::uint32_t mesh = 0;
    std::uint32_t first_bone = 0;
    std::uint32_t first_vertex = 0;     // in the picture's own buffer of such vertices
    std::uint32_t first_submesh = 0;    // of Step::skinned_submeshes
    const world::FlipBook *pages = nullptr;             // a flag's, of `library`; `mesh` is the first of them
    float ahead_seconds = 0;            // of the scene's clock: world::Instance's
};

// The parts of a view, in the order they are drawn. see_through_world: what is see-through and not sorted by distance, wet roads, marks on
// the road, seas; it is a part of the world, and what lies on the world lies on it. The sky shows through its surfaces.
enum class Part : std::uint8_t { world, moving, sky, see_through_world, cars, cockpit, see_through, cockpit_see_through, count };
inline constexpr std::uint32_t kSkinnedVertices = 0xffffu;                // instead of a chunk's number
inline constexpr std::uint32_t kDrawsOfARow = 1u << 14;                    // the draws of a bucket can be told by a number of 14 bits: mesh_words.glsl
inline constexpr std::uint8_t kCarStencil = 1;                            // of the cars and the cockpit, on which no shadow falls; the world's is 0
inline constexpr float kMirrorShown = 1.0f / 7;                           // how high the mirror is shown, of the window

struct Bucket {                         // draws that need no change of state between them
    std::uint32_t first = 0, count = 0; // of the view's candidates
    Part part = Part::world;
    Pipe pipe = Pipe::solid;
    std::uint32_t vertex_chunk = 0, index_chunk = 0;
    bool tests_depth = true, writes_depth = true;
    std::uint8_t stencil = 0;
    TextureWindow window;               // of all their pictures
};

struct Run {                            // of see-through things, in the order they are drawn
    enum class Kind : std::uint8_t { bucket, particles, ribbon } kind = Kind::bucket;
    std::uint32_t first = 0, count = 0; // bucket: which one; particles: records; ribbon: indices
    std::uint32_t record = 0;           // ribbon
    bool tests_depth = true;
    bool soft = false;                  // particles: they fade where they meet a surface; a lamp's glow among smoke makes a run of its own
    TextureWindow window;               // of particles and ribbons
};

struct Row {                            // of alike things, for one draw
    std::uint32_t first = 0, count = 0;
    TextureWindow window;
};

struct ViewPlan {
    View view;                          // without its lists
    std::vector<Mover> movers;
    std::vector<MovedMesh> moved;       // of a player's view and of the mirror's
    std::vector<Candidate> candidates;  // all of the world part first
    std::uint32_t world_count = 0;
    std::uint32_t triangles = 0, world_triangles = 0;   // of all candidates together
    std::vector<Bucket> buckets;        // by first
    std::vector<Run> see_through_world, see_through, cockpit_see_through;
    std::vector<Run> solid_effects;     // ribbons and particles that hide what is behind them: they come with the cars
    Slice candidates_on_card, buckets_on_card;
    std::vector<ParticleRecord> particle_records;
    Slice particles;
    bool has_cockpit = false, has_paint = false;
    std::uint32_t trail_mask = 0;       // a slot
    std::span<const Bucket> of(Part part) const;
};

struct ShadowPlan {
    struct Caster {
        Mover place;
        std::uint32_t chunk = 0, first_index = 0, index_count = 0;
        std::int32_t first_vertex = 0;
        float opacity = 1;              // of the light it keeps off; glass: a part
        float cut = 0;                  // where its picture's alpha is less, there is nothing of it; 0: no holes
        std::uint32_t texture = 0;      // if it has holes: by its number in the window
        std::uint32_t window = 0;       // of `windows`
    };
    Shadow shadow;
    std::vector<Caster> casters;        // the ones with holes last, window by window
    std::vector<TextureWindow> windows;
    float seen = 0;                     // world::seen_size of it in the view that shows it largest; the mirror's counts as it is shown
};

struct SideMirrorPlan {
    ShadowPlan cast;
    std::uint32_t pair = 0, side = 0;   // of Step::side_mirror_pairs, from 1; which of the two
};

struct GroundShadePlan {
    GroundShade shade;
    std::uint32_t texture = 0;          // in its window
    TextureWindow window;
};

struct PlannedQuad {
    std::array<QuadCorner, 4> previous, current;
    core::Vec4 cell{-1e9f, -1e9f, 1e9f, 1e9f};
    std::uint32_t texture = 0;          // in its window
    std::uint32_t mask = kNoMask;       // the same
    std::uint32_t window = 0;           // of PlannedQuads::windows
    // How it is laid over the window. A covering one may have an alpha up to 2, and the console's sum, colour * alpha + what is there *
    // (1 - alpha), turns what is there round then: over a dark road the light of a gear change is amber, over a pale one red. Such a one is
    // laid three times: `over` where its alpha is up to 1, `turn` where it is more, and then `least`, what the sum is at the least there: a
    // colour that is whole by itself has nothing taken off it.
    enum class Lay : std::uint8_t { over, take, turn, least };
    Lay lay = Lay::over;
    bool covers = true, past_whole = false;
    std::uint8_t cut = 0;               // of 255; 0: it is as much there as its alpha says
    std::uint16_t clip = 0;
    Rect mask_place;
};
struct PlannedQuads {
    std::vector<PlannedQuad> quads;
    std::vector<TextureWindow> windows;
};
struct Step {
    std::uint64_t number = 0;           // no two are alike
    double previous_seconds = 0, seconds = 0;              // render::Frame's, as those below
    double previous_scene_seconds = 0, scene_seconds = 0, animation_step = 0;
    std::shared_ptr<const Shelf> shelf;
    std::shared_ptr<const StockScenery> scenery;
    std::vector<ViewPlan> views;
    std::vector<world::TextureScroll> scrolls;          // [0] stands still
    Slice rigs, surfaces;
    std::vector<SkinnedMesh> skinned;
    std::vector<SubmeshRecord> skinned_submeshes;
    std::uint32_t skinned_vertices = 0;
    std::vector<world::BonePose> bones;
    std::vector<ShadowPlan> shadows;
    std::vector<SideMirrorPlan> side_mirrors;
    std::uint32_t side_mirror_pairs = 0;
    std::vector<GroundShadePlan> ground_shades;
    bool has_ribbons = false;
    Slice ribbon_vertices, ribbon_indices, ribbon_records;
    std::vector<TextureWindow> ribbon_windows;          // by record
    std::vector<SunRecord> sun;         // `place` is in the world
    std::vector<Row> sun_rows;
    ScreenEffects effects;
    std::vector<Rect> clips;
    PlannedQuads quads, back_quads, round_quads;
    std::uint32_t surroundings = 0;     // a slot
    bool has_surroundings = false;
    std::shared_ptr<const StockPicture> mirror;         // what the mirror's view draws into; null: there is no such view

    std::unique_ptr<WrittenMemory> memory;              // where the slices lie
};

struct StepContext {
    std::shared_ptr<const Shelf> shelf;
    TextureTable *textures = nullptr;
    std::shared_ptr<BufferPool> buffers;
    core::JobPool *jobs = nullptr;
    std::shared_ptr<const StockPicture> mirror;
    bool past_white = false;            // the window shows more than white
};

core::Result<std::shared_ptr<const Step>> plan_step(const Frame &frame, const StepContext &context);

// The picture a surface shows in the frame's step, a slot.
std::uint32_t picture_at(const StockMaterial &material, const Frame &frame);

// How many frames there are from a motion's start to its start again.
std::uint32_t frames_of_a_round(const world::RigidMotion &motion, double animation_step);

// Where a mover is at `fraction` between the two moments, in a scene whose clock then shows `seconds`. Below 0: before the first of them.
core::Affine place_of(const Mover &mover, float fraction, double seconds, double step_seconds, core::Vec3 eye);

} // namespace render
