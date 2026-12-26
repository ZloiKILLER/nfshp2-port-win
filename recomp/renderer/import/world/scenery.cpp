#include "import/world/scenery.h"

#include <bit>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "import/world/model_maker.h"

namespace disc {
namespace {

constexpr core::NameHash kSky = core::name_hash("SKYDOME"), kReflectionSky = core::name_hash("SKYDOME_ENVMAP");

bool all_face_camera(const SceneryKind &kind)
{
    for (const SceneryKind::Lod &lod : kind.lods)
        if (lod.model.valid() && !lod.faces_camera) return false;
    return true;
}

world::InstanceFlags flags_of(unsigned bits)
{
    world::InstanceFlags flags;
    flags.set(world::InstanceFlag::not_in_reflection, (bits & kNotInReflection) != 0);
    flags.set(world::InstanceFlag::raised_in_reflection, (bits & kRaisedInReflection) != 0 && !(bits & kInPlace));      // what is in place has no placement to raise
    return flags;
}

world::Instance instance_of(std::uint64_t id, world::ModelId model, const core::Affine &pose, unsigned bits)
{
    world::Instance instance;
    instance.id = instance.owner = id;
    instance.model = model;
    instance.current = instance.previous = pose;
    instance.flags = flags_of(bits);
    return instance;
}

// Where in its motion a thing starts that may start anywhere: the game draws one of 256 steps for each kind of a section. Here it is the
// same one each time.
float start_of(int section, std::size_t kind)
{
    std::uint32_t n = static_cast<std::uint32_t>(section) * 0x9e3779b9u + static_cast<std::uint32_t>(kind) * 0x85ebca6bu;
    n = (n ^ n >> 15) * 0x2c1b3c6du;
    return static_cast<float>((n ^ n >> 12) % 256) / 60;
}

// The places of a section in the order the game goes through them: a box's things, then its boxes from the last one on.
std::vector<std::uint32_t> in_the_games_order(const std::vector<SceneryBox> &tree)
{
    std::vector<std::uint32_t> places, open;
    if (!tree.empty()) open.push_back(0);
    while (!open.empty()) {
        const SceneryBox &box = tree[open.back()];
        open.pop_back();
        places.insert(places.end(), box.places.begin(), box.places.end());
        open.insert(open.end(), box.boxes.begin(), box.boxes.end());
    }
    return places;
}

// By place: whether a later thing of the same shape, but with other pictures, stands exactly there. On tracks 61, 62, 64 and 65 a "do not enter" and a "speed limit 60" are
// one sign's two faces in one plane. The game drew both; its depth was in steps too coarse to tell them apart (a centimetre at 50 metres) and the
// later one stayed. A finer depth tells them apart by the last bits, and both showed in patches.
std::vector<bool> under_another(const SceneryFileSection &section, const ModelMaker &maker, unsigned not_there)
{
    std::vector<bool> under(section.places.size());
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> at;                   // by where they stand: those met so far
    for (const std::uint32_t i : in_the_games_order(section.tree)) {
        const SceneryPlace &place = section.places[i];
        if (place.bits & not_there) continue;
        const core::Vec3 o = place.pose.origin;
        std::vector<std::uint32_t> &here = at[(std::uint64_t{std::bit_cast<std::uint32_t>(o.x)} << 32 | std::bit_cast<std::uint32_t>(o.y)) ^ std::uint64_t{std::bit_cast<std::uint32_t>(o.z)} << 16];
        for (const std::uint32_t n : here) {
            const SceneryPlace &before = section.places[n];
            if (n != i && !under[n] && before.pose == place.pose && before.bits == place.bits && maker.same_shape_other_pictures(section.kinds[before.kind], section.kinds[place.kind])) under[n] = true;
        }
        here.push_back(i);
    }
    return under;
}

// A section's boxes with the numbers of the scene's instances. What was left out has none.
std::vector<world::Section::Node> scene_tree(const std::vector<SceneryBox> &tree, const std::vector<std::uint32_t> &instances)
{
    std::vector<world::Section::Node> nodes;
    for (const SceneryBox &box : tree) {
        world::Section::Node node{box.box, box.boxes, {}};
        for (std::uint32_t place : box.places)
            if (instances[place] != world::kNone) node.instances.push_back(instances[place]);
        nodes.push_back(std::move(node));
    }
    return nodes;
}

} // namespace

core::Result<bool> place_scenery(LibraryBuilder &builder, std::vector<SceneryFileSection> &sections, std::vector<Solid> &solids, std::vector<Solid> &shared,
                                 world::TrackScene &scene, TrackReport &report)
{
    ModelMaker maker(builder, solids, shared, report);
    // The points of a model that stands in the world as it is are the world's, whatever place it is listed at: another list's place is the first's.
    for (SceneryFileSection &section : sections)
        for (SceneryPlace &place : section.places) {
            if (!(place.bits & kInPlace)) continue;
            const auto &lods = section.kinds[place.kind].lods;
            bool second = false;
            for (const SceneryKind::Lod &lod : lods)
                if (const std::optional<core::Vec3> origin = lod.model.valid() ? maker.origin_of(lod.model) : std::nullopt) {
                    second = !(*origin == place.pose.origin);
                    place.pose = core::translation(*origin);
                    break;
                }
            for (const SceneryKind::Lod &lod : lods)
                if (lod.model.valid()) second |= !maker.stands_at(lod.model, place.pose.origin);
            report.second_places += second;
        }

    const unsigned left_out = scene.direction == world::Direction::forward ? kNotForward : kNotBackward;
    std::unordered_set<std::uint32_t> in_place;         // models
    std::uint64_t next_id = 0;
    for (const SceneryFileSection &section : sections) {
        world::Section out;
        out.number = section.number;
        out.first_instance = static_cast<std::uint32_t>(scene.instances.size());
        std::vector<std::uint32_t> instances(section.places.size(), world::kNone);         // by place
        const std::vector<bool> under = under_another(section, maker, kNeverDrawn | left_out);
        for (std::size_t i = 0; i < section.places.size(); ++i) {
            const SceneryPlace &place = section.places[i];
            const SceneryKind &kind = section.kinds[place.kind];
            const std::uint64_t id = ++next_id;         // the same in both directions
            ++report.places;
            if (kind.lods[0].model == kSky || kind.lods[0].model == kReflectionSky) {
                std::optional<world::Instance> &sky = kind.lods[0].model == kSky ? scene.sky : scene.reflection_sky;
                if (sky) continue;
                const world::ModelId model = maker.sky_model(kind.lods[0].model);
                if (model.valid()) sky = instance_of(id, model, place.pose, 0);
                continue;
            }
            if (place.bits & (kNeverDrawn | left_out)) {
                ++(place.bits & kNeverDrawn ? report.never_drawn : report.other_direction);
                continue;
            }
            if (under[i]) {
                ++report.under_another;
                continue;
            }
            const world::ModelId model = maker.model_of(kind);
            if (!model.valid()) {
                ++report.without_model;
                continue;
            }
            report.raised_in_reflection += (place.bits & kRaisedInReflection) != 0;
            report.mirrored += core::determinant(place.pose) < 0;
            if (place.bits & kInPlace) report.listed_again += !in_place.insert(kind.lods[0].model.value).second;
            instances[i] = static_cast<std::uint32_t>(scene.instances.size());
            // what always turns to the camera does so whichever way it was put
            world::Instance &instance = scene.instances.emplace_back(instance_of(id, model, all_face_camera(kind) ? core::translation(place.pose.origin) : place.pose, place.bits));
            scene.in_place.push_back((place.bits & kInPlace) != 0);
            if (maker.starts_anywhere(kind)) instance.ahead_seconds = start_of(section.number, place.kind);
            out.bounds.join(place.box);
        }
        out.instance_count = static_cast<std::uint32_t>(scene.instances.size()) - out.first_instance;
        out.nodes = scene_tree(section.tree, instances);
        if (!out.nodes.empty()) out.bounds = out.nodes.front().bounds;
        scene.sections.push_back(std::move(out));
    }
    report.sections = static_cast<int>(sections.size());
    if (!scene.sky) return core::Error{"no sky"};
    return true;
}

} // namespace disc
