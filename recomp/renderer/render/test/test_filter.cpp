// TextureFilter: which level of detail of a picture a wall shows and which of its texels, on a card.
#include <array>
#include <cmath>

#include "core/log.h"
#include "picture_tools.h"
#include "test_pictures.h"

namespace {

constexpr int kSize = 64, kLevels = 7;
constexpr float kLines = 480;
float grey_of(int level) { return static_cast<float>(30 + 35 * level); }

struct Wall {
    world::LevelRule rule;
    int picture = 0;
};
constexpr float kRepeats = 1.5f, kSteepRepeats = 3 + 1.0f / 16;
const std::array<Wall, 8> kWalls{{{{}, 0}, {{world::LevelRule::kUnsaid}, 0}, {{world::LevelRule::kSmallest}, 0}, {{kRepeats}, 0}, {{kSteepRepeats, 2}, 0},
                                  {{world::LevelRule::kUnsaid}, 1}, {{world::LevelRule::kSmallest}, 1}, {{world::LevelRule::kSmallest}, 2}}};

// The first picture has levels of one grey each, the others are stripes; the last one is smooth when small. A model for each wall, 2 x 2
// metres and facing -x.
world::AssetLibrary walls()
{
    world::AssetLibrary own;
    own.name = "filter";
    world::Texture levels;
    levels.name = "levels", levels.width = levels.height = kSize, levels.levels = kLevels;
    levels.rgba.resize(levels.level_offset(kLevels), 255);
    for (int level = 0; level < kLevels; ++level)
        for (std::size_t i = levels.level_offset(level); i < levels.level_offset(level + 1); ++i)
            if (i % 4 != 3) levels.rgba[i] = static_cast<std::uint8_t>(grey_of(level));
    world::Texture stripes;
    stripes.name = "stripes", stripes.width = stripes.height = 8;
    stripes.rgba.resize(8 * 8 * 4, 255);
    for (std::size_t i = 0; i < stripes.rgba.size(); ++i)
        if (i % 4 != 3 && i / 4 % 2 == 0) stripes.rgba[i] = 0;
    own.textures = {levels, stripes, stripes};
    own.textures[2].smooth_when_small = true;
    for (std::uint32_t i = 0; i < own.textures.size(); ++i) {
        world::Material m;
        m.name = own.textures[i].name;
        m.texture = world::TextureId{i};
        own.materials.push_back(m);
    }
    for (const Wall &w : kWalls) {
        world::Mesh mesh;
        for (const float y : {1.0f, -1.0f})
            for (const float z : {-1.0f, 1.0f}) mesh.vertices.push_back({{0, y, z}, {-1, 0, 0}, {1, 1, 1, 1}, {0.5f - y * 0.5f, 0.5f - z * 0.5f}, w.rule});
        mesh.indices = {0, 2, 1, 1, 2, 3};
        world::Submesh s;
        s.material = world::MaterialId{static_cast<std::uint32_t>(w.picture)};
        s.vertex_count = 4, s.index_count = 6;
        for (const world::Vertex &v : mesh.vertices) s.bounds.add(v.position);
        mesh.bounds = s.bounds;
        mesh.submeshes.push_back(s);
        world::Model model;
        model.bounds = mesh.bounds, model.radius = 1.5f;
        model.lods.push_back({world::MeshId{static_cast<std::uint32_t>(own.meshes.size())}, world::kSmallestDrawn, false});
        own.meshes.push_back(mesh);
        own.models.push_back(model);
    }
    return own;
}

float shown_grey(float level)
{
    const float l = std::clamp(level, 0.0f, static_cast<float>(kLevels - 1)), low = std::floor(l);
    return grey_of(static_cast<int>(low)) + (l - low) * 35;
}

} // namespace

void test_filter(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Card card(info);
    auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
    CHECK(made.ok());
    if (!made) return;
    render::Renderer &r = **made;
    generated::Loaded loaded;
    const auto library = r.add_library(walls());
    CHECK(generated::load(r, town, loaded) && library.ok());
    if (!library) return;
    const auto choose = [&](render::TextureFilter filter, int anisotropy = 1) {
        render::RenderSettings s;
        s.ambient_occlusion = render::Quality::off, s.antialiasing = render::Antialiasing::off;
        s.filter = filter, s.anisotropy = anisotropy;
        r.set_settings(s);
    };
    float focal = 0;                                    // the camera's, in lines of the game's picture
    // the middle of a wall that takes half of the picture's height
    const auto look = [&](std::size_t wall, float away) {
        world::Instance thing;
        thing.id = 1, thing.library = *library, thing.model = world::ModelId{static_cast<std::uint32_t>(wall)};
        thing.current = core::translation({away, 0, 0});
        const float size = away * 0.25f;
        thing.current.y = thing.current.y * size, thing.current.z = thing.current.z * size;
        thing.previous = thing.current;
        const auto scenery = r.add_scenery(*library, {&thing, 1}, {});
        CHECK(scenery.ok());
        if (!scenery) return core::Image{};
        render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
        f.scenery = *scenery;
        for (render::View &v : f.views) {
            v.instances.clear();
            v.scenery = {{0, 0}};
            v.lines = kLines;
            v.current.position = {};
            v.current.forward = {1, 0, 0};
            v.previous = v.current;
            focal = kLines / 2 / std::tan(v.current.fov_y / 2);
        }
        CHECK(r.submit(f).ok());
        core::Image p = card.picture(r, nullptr, 3);
        r.remove_scenery(*scenery);
        return p;
    };
    const auto middle = [&](std::size_t wall, float away) {
        const core::Image p = look(wall, away);
        return p.rgba.empty() ? -1.0f : colour_at(p, kWidth / 2, kHeight / 2).x;
    };
    const auto greys = [&](std::size_t wall) {          // pixels between the stripes' black and white
        const core::Image p = look(wall, 10);
        int n = 0;
        for (int y = -40; y <= 40 && !p.rgba.empty(); ++y)
            for (int x = -80; x <= 80; ++x)
                if (const float c = colour_at(p, kWidth / 2 + x, kHeight / 2 + y).x; c > 20 && c < 235) ++n;
        return n;
    };

    choose(render::TextureFilter::own);
    middle(1, 3);                                       // the camera's focal length is known from here on
    for (const float away : {3.0f, 11.0f, 60.0f, 340.0f, 1200.0f}) {
        const float far = std::log2(away / focal), detail = std::log2(static_cast<float>(kSize));
        const std::array<float, 5> wanted{0, far, kLevels - 1, far + kRepeats + detail, far * 2 + kSteepRepeats + detail};
        for (std::size_t wall = 1; wall < wanted.size(); ++wall) {
            const float seen = middle(wall, away), right = shown_grey(wanted[wall]);
            if (!CHECK(std::abs(seen - right) <= 3)) std::printf("  %s, wall %zu at %.0f m: %.0f, not %.0f\n", info.called().c_str(), wall, static_cast<double>(away), static_cast<double>(seen), static_cast<double>(right));
        }
    }
    const float by_card = middle(0, 60);
    const int large_own = greys(5), small_own = greys(6), small_smooth = greys(7);
    choose(render::TextureFilter::smooth);
    CHECK(std::abs(middle(0, 60) - by_card) <= 1 && std::abs(middle(4, 60) - by_card) <= 1);           // the card's own measure, whatever the rule
    CHECK(greys(6) > 1000);
    choose(render::TextureFilter::nearest, 16);
    for (const float away : {3.0f, 1200.0f})
        for (std::size_t wall = 0; wall < 5; ++wall) CHECK(std::abs(middle(wall, away) - grey_of(0)) <= 1);
    const int raw = greys(5);
    std::printf("%s: pixels between two texels: large %d, small %d, small and smooth %d, raw %d\n", info.called().c_str(), large_own, small_own, small_smooth, raw);
    CHECK(large_own > 1000 && small_own == 0 && small_smooth > 1000 && raw == 0);

    // a flat picture, much finer one way than the other as a map that lies at a slant, is the same whatever the player chose
    std::vector<core::Image> flat;
    for (const auto &[filter, anisotropy] : {std::pair{render::TextureFilter::nearest, 1}, {render::TextureFilter::own, 1}, {render::TextureFilter::smooth, 1}, {render::TextureFilter::smooth, 16}}) {
        choose(filter, anisotropy);
        render::Frame f = generated::frame_at(loaded, town, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
        f.quads.clear();
        for (const int picture : {0, 1}) {
            render::Quad &q = f.quads.emplace_back();
            q.texture = {*library, world::TextureId{static_cast<std::uint32_t>(picture)}};
            q.owner = static_cast<std::uint64_t>(picture) + 1;
            const float left = 100 + 200.0f * static_cast<float>(picture);
            for (std::size_t i = 0; i < 4; ++i) q.current[i] = {.position = {left + (i % 2 ? 160.0f : 0.0f), i / 2 ? 260.0f : 100.0f}, .uv = {i % 2 ? 2.5f : 0.0f, i / 2 ? 20.0f : 0.0f}};
            q.previous = q.current;
            q.repeats = true;
        }
        CHECK(r.submit(f).ok());
        flat.push_back(card.picture(r, nullptr, 3));
    }
    float apart = 0, seen = 0;
    for (const core::Image &one : flat)
        for (int y = 104; y < 256 && !one.rgba.empty() && !flat.front().rgba.empty(); ++y)
            for (int x = 104; x < 456; ++x) {
                if (x > 256 && x < 304) continue;
                const core::Vec3 of_one = colour_at(one, x, y), first = colour_at(flat.front(), x, y);
                apart = std::max(apart, std::abs(of_one.x - first.x)), seen = std::max(seen, first.x);
            }
    std::printf("%s: a flat picture differs by %.1f of 255 between the filters\n", info.called().c_str(), static_cast<double>(apart));
    CHECK(apart == 0 && seen > 50);
    CHECK(core::logged_errors() == errors);
}
