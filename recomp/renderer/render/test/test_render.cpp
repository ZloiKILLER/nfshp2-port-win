#include <algorithm>

#include "core/log.h"
#include "core/testing.h"
#include "render/renderer.h"
#include "render/visibility.h"
#include "test_pictures.h"

namespace {

world::TrackScene two_sections()
{
    world::TrackScene scene;
    scene.assets.meshes.emplace_back();
    world::Model model;
    model.radius = 5;
    model.bounds = {{-1, -1, -1}, {1, 1, 1}};
    model.lods = {{world::MeshId{0}, 0.06f}, {world::MeshId{0}, world::kSmallestDrawn}};
    scene.assets.models.push_back(model);
    for (int s : {1, 150}) {
        world::Section section{.number = s, .first_instance = static_cast<std::uint32_t>(scene.instances.size()), .instance_count = 2};
        for (float x : {200.0f, 20.0f}) {
            world::Instance i;
            i.model = world::ModelId{0};
            i.previous = i.current = core::translation({x, 0, 0});
            scene.instances.push_back(i);
        }
        scene.sections.push_back(section);
    }
    scene.zones.push_back({.number = 7, .outline = {{100, -10}, {120, -10}, {120, 10}, {100, 10}}, .sections = {150}});
    return scene;
}

// Two sheets of water at one place, among other things that change places in the list as the camera goes: which of the two comes first is
// not left to the sorting, or they flicker.
void test_one_place()
{
    world::TrackScene scene;
    world::Model model;
    model.radius = 5;
    model.bounds = {{-1, -1, -1}, {1, 1, 1}};
    model.lods = {{world::MeshId{0}, world::kSmallestDrawn}};
    scene.assets.models.push_back(model);
    constexpr std::uint32_t kThings = 400, kLower = 130, kUpper = 200;
    for (std::uint32_t i = 0; i < kThings; ++i) {
        world::Instance thing;
        thing.model = world::ModelId{0};
        const core::Vec3 place{static_cast<float>(i * 37 % 101), static_cast<float>(i * 53 % 97) - 48, 0};
        thing.previous = thing.current = core::translation(i == kLower || i == kUpper ? core::Vec3{40, 0, 0} : place);
        scene.instances.push_back(thing);
    }
    scene.sections.push_back({.number = 1, .first_instance = 0, .instance_count = kThings});

    std::vector<render::VisibleInstance> seen;
    int in_turn = 0, other_way = 0;
    for (int step = 0; step < 300; ++step) {
        world::Camera camera;
        camera.position = {static_cast<float>(step) * 0.05f - 10, static_cast<float>(step % 40) * 0.1f, 1};
        render::find_visible_scenery(scene, camera, camera, {}, seen);
        const auto at = [&seen](std::uint32_t index) { return std::ranges::find(seen, index, &render::VisibleInstance::index); };
        if (at(kLower) == seen.end() || at(kUpper) == seen.end()) continue;
        ++(at(kLower) < at(kUpper) ? in_turn : other_way);
    }
    CHECK(in_turn == 300 && other_way == 0);
}

} // namespace

// test_render [vulkan|direct3d11|both]: the pictures by one of the two alone; with "light" after it, only the rules of light and the view
// from behind the wheel, with "joined" the edges out of the pictures before, with "white" a screen that shows more than white, with "two" what two players see, with "every" each setting
// and effect by itself, with "counted" lists of draws whose number is misread. "both" is for these: the two ways are compared too. test_render cards: nothing but what a card is asked for by itself
int main(int count, char **words)
{
    core::echo_log_to_console(true);
    if (count > 1 && std::string_view(words[1]) == "cards") {
        test_cards(nullptr);
        return core::testing::failures("cards");
    }
    constexpr std::string_view kGroups[] = {"light", "joined", "white", "two", "every", "counted"};
    if (count > 2 && std::ranges::find(kGroups, std::string_view(words[2])) != std::end(kGroups)) {
        test_pictures(std::string_view(words[1]) == "both" ? nullptr : words[1], words[2]);
        return core::testing::failures(words[2]);
    }
    const world::TrackScene scene = two_sections();
    std::vector<render::VisibleInstance> seen;
    world::Camera camera;
    render::find_visible_scenery(scene, camera, camera, {}, seen);
    CHECK(seen.size() == 2 && seen[0].index == 1 && seen[0].lod == 0 && seen[1].index == 0 && seen[1].lod == 1);
    const std::uint8_t hidden[] = {0, 1, 0, 0};
    render::find_visible_scenery(scene, camera, camera, {.hidden = hidden}, seen);
    CHECK(seen.size() == 1 && seen[0].index == 0);
    render::find_visible_scenery(scene, camera, camera, {.farthest = 32}, seen);
    CHECK(seen.size() == 1 && seen[0].index == 1);
    render::find_visible_scenery(scene, camera, camera, {.farthest = 19.5f}, seen);
    CHECK(seen.size() == 1);                            // a part of it is nearer: its bounds are 2 metres long
    render::find_visible_scenery(scene, camera, camera, {.farthest = 18}, seen);
    CHECK(seen.empty());
    camera.position = {110, 0, 0};
    render::find_visible_scenery(scene, camera, camera, {}, seen);
    CHECK(seen.size() == 1 && seen[0].index == 2);      // in the zone: only its far section, only what is ahead
    CHECK(render::zone_at(scene, {110, 0, 0}) && !render::zone_at(scene, {90, 0, 0}));
    test_one_place();

    const auto renderer = render::Renderer::create({});
    CHECK(renderer.ok());
    if (!renderer.ok()) core::log_error("{}", renderer.error());
    if (renderer.ok()) {
        const auto library = (*renderer)->add_library({});
        CHECK(library.ok());
        CHECK((*renderer)->submit({}).ok());
    }
    test_parts();
    test_cards(count > 1 ? words[1] : nullptr);
    test_window(count > 1 ? words[1] : nullptr);
    test_pictures(count > 1 ? words[1] : nullptr);
    return core::testing::failures("render");
}
