#include "import/car/car_parts.h"

#include <algorithm>
#include <format>

#include "import/car/car_tables.h"
#include "import/common/seen_pixels.h"

namespace disc {
namespace {

using world::CarPartKind;

constexpr float kWiperSize = seen_size_of_pixels(40);       // as body_sizes()

float near_only() { return body_sizes()[1]; }           // mirrors, brakes, marks, blurred wheels: with the two nearest bodies
float not_far() { return body_sizes()[2]; }             // wheels, plates

bool is_left(std::size_t wheel) { return wheel == 0 || wheel == 3; }
bool is_front(std::size_t wheel) { return wheel < 2; }

} // namespace

CarAssembler::CarAssembler(LibraryBuilder &builder, CarSurfaces &surfaces, const CarRecord &car, const std::vector<Solid> &models,
                           const std::vector<Solid> &dashboard, const std::vector<world::DamageModel> &damage)
    : builder_(builder), surfaces_(surfaces), car_(car), damage_(damage)
{
    for (const auto *list : {&models, &dashboard})
        for (const Solid &s : *list) solids_.emplace(s.hash.value, &s);
}

const Solid *CarAssembler::solid(std::string_view ending) const
{
    const auto at = solids_.find(core::name_hash(std::format("{}_{}", car_.models, ending)).value);
    return at == solids_.end() ? nullptr : at->second;
}

world::MeshId CarAssembler::mesh_of(const Level &level)
{
    const auto known = meshes_.find(level.solid->hash.value);
    if (known != meshes_.end()) return known->second;
    Solid copy = *level.solid;
    surfaces_.put_right(copy, level.far_body);
    const bool dents = std::any_of(damage_.begin(), damage_.end(), [&](const auto &d) { return d.hash == level.solid->hash; });
    const SamePlace settled = settle_same_places(copy, [&](const Part &part) { return surfaces_.see_through(part); }, dents);
    same_places_.left_out += settled.left_out;
    same_places_.raised += settled.raised;
    same_places_.still += settled.still;

    MeshWish wish;
    wish.keep_file_order = dents;
    wish.slot_of = [&](core::NameHash picture) { return surfaces_.slot_of(picture); };
    const world::MeshId mesh = builder_.add_mesh(copy, wish);
    meshes_.emplace(level.solid->hash.value, mesh);
    if (level.solid == solid("A")) first_body_ = std::move(copy);
    return mesh;
}

world::ModelId CarAssembler::model_of(const std::vector<Level> &levels)
{
    const Solid &nearest = *levels.front().solid;
    const auto known = models_.find(nearest.hash.value);
    if (known != models_.end()) return known->second;
    world::Model model;
    model.name = nearest.name;
    model.hash = nearest.hash;
    model.radius = kCarBall;                            // the game measures the car, not the part
    model.motion = nearest.motion;
    model.motion.waits_for_trigger = !model.motion.frames.empty();
    for (const Level &level : levels) {
        model.lods.push_back({mesh_of(level), level.smallest_size});
        model.bounds.join(builder_.so_far()[model.lods.back().mesh].bounds);
    }
    const world::ModelId id = builder_.add_model(std::move(model));
    models_.emplace(nearest.hash.value, id);
    return id;
}

void CarAssembler::add(CarPartKind kind, int place, world::ModelId model, const core::Affine &rest, const Solid *dents)
{
    world::CarPart part{kind, place, model, rest, -1};
    if (dents) {
        const auto at = std::find_if(damage_.begin(), damage_.end(), [&](const auto &d) { return d.hash == dents->hash; });
        if (at != damage_.end()) part.damage = static_cast<int>(at - damage_.begin());
    }
    parts_->push_back(part);
}

std::string CarAssembler::add_bodies()
{
    std::vector<Level> levels;
    for (const char *ending : {"A", "B", "C", "D"})
        if (const Solid *s = solid(ending)) levels.push_back({s, 0, levels.size() >= 2});
    if (levels.empty() || !solid("A")) return "it has no body";
    // A farther body takes over only where there is one. Traffic has three: its first does for the first two steps.
    const std::size_t skipped = car_.use == world::CarUse::traffic ? 1 : 0;
    for (std::size_t i = 0; i < levels.size(); ++i)
        levels[i].smallest_size = i + 1 < levels.size() && i + skipped < body_sizes().size() ? body_sizes()[i + skipped] : world::kSmallestDrawn;
    add(CarPartKind::body, 0, model_of(levels), {}, levels.front().solid);
    return {};
}

std::string CarAssembler::add_wheels()
{
    auto levels_of = [&](std::string_view axle) {
        std::vector<Level> levels;
        for (const char *ending : {"A", "B", "C"})
            if (const Solid *s = solid(std::format("TIRE_{}_{}", axle, ending))) levels.push_back({s, 0});
        for (std::size_t i = 0; i < levels.size(); ++i) levels[i].smallest_size = i + 1 < levels.size() ? body_sizes()[i] : not_far();
        return levels;
    };
    auto either = [&](std::initializer_list<const char *> endings) -> const Solid * {
        for (const char *ending : endings)
            if (const Solid *s = solid(ending)) return s;
        return nullptr;
    };
    const std::vector<Level> front = levels_of("FRONT");
    std::vector<Level> rear = levels_of("REAR");
    if (front.empty()) return "it has no wheels";
    if (rear.empty()) rear = front;

    for (std::size_t w = 0; w < car_.wheels.size(); ++w) {
        const int number = static_cast<int>(w);
        core::Affine rest = translation(car_.wheels[w].position + core::Vec3{0, car_.wheels[w].side_shift, 0});
        // the models are of the right side: the left wheels are turned half round, the left brakes are the right ones in a mirror
        const core::Affine turned = is_left(w) ? rest * core::rotation_z(core::kPi) : rest;
        const core::Affine mirrored = is_left(w) ? rest * core::Affine{{1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {}} : rest;
        add(CarPartKind::wheel, number, model_of(is_front(w) ? front : rear), turned);
        const Solid *blur = is_front(w) ? either({"WHEEL_BLUR", "WHEEL_BLUR_F"}) : either({"WHEEL_BLUR", "WHEEL_BLUR_R", "WHEEL_BLUR_F"});
        if (blur) add(CarPartKind::wheel_blur, number, model_of({{blur, near_only()}}), turned);
        const Solid *brake = is_front(w) ? solid("BRAKE_FRONT") : either({"BRAKE_REAR", "BRAKE_FRONT"});
        if (brake) add(CarPartKind::brake, number, model_of({{brake, near_only()}}), mirrored);
    }
    return {};
}

void CarAssembler::add_small_parts()
{
    struct Small {
        const char *ending;
        CarPartKind kind;
        int place;
        float smallest_size;
    };
    const Small list[] = {
        {"SIDE_MIRROR_LEFT", CarPartKind::side_mirror, 0, near_only()},       {"SIDE_MIRROR_RIGHT", CarPartKind::side_mirror, 1, near_only()},
        {"LICENSE_PLATE_FRONT", CarPartKind::licence_plate, 0, not_far()},    {"LICENSE_PLATE_REAR", CarPartKind::licence_plate, 1, not_far()},
        {"WIPER_RIGHT", CarPartKind::wiper, 0, kWiperSize},                   {"WIPER_LEFT", CarPartKind::wiper, 1, kWiperSize},
    };
    for (const Small &small : list)
        if (const Solid *s = solid(small.ending))
            add(small.kind, small.place, model_of({{s, small.smallest_size}}), small.kind == CarPartKind::wiper ? s->pivot : core::Affine{});
}

void CarAssembler::add_marks()
{
    const Solid *marks = solid("SCUFFS");
    if (!marks) return;
    Solid copy = *marks;
    surfaces_.put_right(copy, false);
    for (Part &part : copy.parts) part.lit = part.reflects = part.gloss = part.hidden = false;      // drawn as they are, without light
    raised_marks_ = raise_marks(copy, first_body_);
    MeshWish wish;
    wish.keep_file_order = true;
    world::Model model;
    model.name = marks->name;
    model.hash = marks->hash;
    model.radius = kCarBall;
    model.lods.push_back({builder_.add_mesh(copy, wish), near_only()});
    model.bounds = builder_.so_far()[model.lods.front().mesh].bounds;
    add(CarPartKind::scuffs, 0, builder_.add_model(std::move(model)), {}, marks);
}

void CarAssembler::add_dashboard()
{
    struct Inside {
        const char *ending;
        CarPartKind kind;
    };
    for (const Inside &inside : {Inside{"DASH", CarPartKind::dashboard}, Inside{"DASH_WINDOW", CarPartKind::dashboard_glass},
                                 Inside{"DASH_WHEEL", CarPartKind::steering_wheel}, Inside{"SPEED_NEEDLE", CarPartKind::speedometer_needle},
                                 Inside{"TACH_NEEDLE", CarPartKind::tachometer_needle}}) {
        const Solid *s = solid(inside.ending);
        if (!s) continue;
        core::Affine rest;                              // the wheel turns about its own x, which leans; the needles about the car's
        if (inside.kind == CarPartKind::steering_wheel) rest = s->pivot;
        if (inside.kind == CarPartKind::speedometer_needle || inside.kind == CarPartKind::tachometer_needle) rest = core::translation(s->pivot.origin);
        add(inside.kind, 0, model_of({{s, 0}}), rest);
    }
}

std::string CarAssembler::assemble(std::vector<world::CarPart> &parts)
{
    parts_ = &parts;
    std::string error = add_bodies();
    if (error.empty()) error = add_wheels();
    if (!error.empty()) return error;
    add_small_parts();
    add_marks();
    add_dashboard();
    return {};
}

} // namespace disc
