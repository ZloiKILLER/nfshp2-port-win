#include "import/cars.h"

#include <algorithm>
#include <format>

#include "import/car/car_extras.h"
#include "import/car/car_list.h"
#include "import/car/car_parts.h"
#include "import/car/car_tables.h"
#include "import/car/damage.h"
#include "import/car/looks.h"
#include "import/car/markers.h"
#include "import/car/shadow_outline.h"
#include "import/car/surfaces.h"
#include "import/car/texts.h"

namespace disc {
namespace {

constexpr const char *kListFile = "GLOBAL/GLOBALB.BUN";
constexpr const char *kTextFile = "LANGUAGES/FE_ENGLISH.lang";

struct ModelFile {
    std::shared_ptr<const core::Bytes> bytes;
    std::vector<Solid> solids;
};
core::Result<ModelFile> read_models(Loading &loading, const std::string &name)
{
    const auto bytes = loading.file(name);
    if (!bytes) return core::Error{bytes.error()};
    core::Result<std::vector<Solid>> solids = read_solids(**bytes);
    if (!solids) return core::Error{std::format("{}: {}", name, solids.error())};
    return ModelFile{*bytes, std::move(*solids)};
}

world::CarFacts facts_of(Loading &loading, const CarRecord &car)
{
    world::CarFacts facts;
    const auto texts = car_texts();
    const auto at = std::find_if(texts.begin(), texts.end(), [&](const CarTexts &t) { return t.car == car.number; });
    if (at != texts.end())
        if (const auto file = loading.file(kTextFile)) facts.full_name = find_text(**file, at->full_name);
    if (facts.full_name.empty()) facts.full_name = car.name;            // cops and traffic: the game never names them
    facts.maker = car.maker;
    facts.use = car.use;
    facts.open_top = car.open_top;
    facts.center_of_gravity = car.center_of_gravity;
    facts.headlight_position = car.headlight_position;
    facts.headlight_fov = car.headlight_fov;
    facts.driver_offset = car.driver_offset;
    facts.steering_wheel_offset = car.steering_wheel_offset;
    facts.default_skin = car.default_skin;
    return facts;
}

const SkinRecord *first_skin(const CarList &list, const CarRecord &car)
{
    const SkinRecord *first = nullptr;
    for (const SkinRecord &skin : list.skins) {
        if (skin.car != car.number) continue;
        if (skin.number == car.default_skin) return &skin;
        if (!first) first = &skin;
    }
    return first;
}

} // namespace

std::vector<std::string> list_cars(const core::FileTree &data)
{
    std::vector<std::string> cars;
    for (const std::string &file : data.list("CARS", "/GEOMETRY.geo")) {
        const std::size_t from = file.find('/') + 1;
        cars.push_back(file.substr(from, file.find('/', from) - from));
    }
    return cars;
}

core::Result<ImportedCar> import_car(Loading &loading, std::string_view name, CarLightKit kit)
{
    auto failed = [&](const std::string &text) { return core::Error{std::format("car {}: {}", name, text)}; };
    const auto list_file = loading.file(kListFile);
    if (!list_file) return failed(list_file.error());
    const core::Result<CarList> list = read_car_list(**list_file);
    if (!list) return failed(list.error());
    const CarRecord *car = find_car(*list, name);
    if (!car) return failed("not in the game's list");
    const SkinRecord *skin = first_skin(*list, *car);
    if (!skin) return failed("it has no skin");

    const core::Result<ModelFile> models = read_models(loading, std::format("CARS/{}/GEOMETRY.geo", car->models));
    if (!models) return failed(models.error());
    std::vector<Solid> dashboard;
    const std::string dashboard_file = std::format("CARS/{}/DASHGEOM.geo", car->models);
    if (car->has_dashboard && loading.data().has(dashboard_file)) {
        core::Result<ModelFile> inside = read_models(loading, dashboard_file);
        if (!inside) return failed(inside.error());
        dashboard = std::move(inside->solids);
    }
    core::Result<std::vector<world::DamageModel>> damage = read_damage(*models->bytes);
    if (!damage) return failed(damage.error());
    const core::Result<SurfaceBook> book = SurfaceBook::read(loading);
    if (!book) return failed(book.error());

    LibraryBuilder builder(loading, car->name);
    for (const char *file : SurfaceBook::kPictureFiles)
        if (const auto added = builder.add_pictures(file); !added) return failed(added.error());
    if (const auto added = builder.add_light_materials(SurfaceBook::kLightFile); !added) return failed(added.error());
    builder.use_surface_rule(true);
    builder.use_menu_light_materials(kit == CarLightKit::showroom);

    ImportedCar out;
    CarSurfaces surfaces(*book, *car, *skin);
    CarAssembler assembler(builder, surfaces, *car, models->solids, dashboard, *damage);
    if (const std::string error = assembler.assemble(out.car.parts); !error.empty()) return failed(error);
    if (const std::string error = add_looks(builder, *book, surfaces, *list, *car, kit, out); !error.empty()) return failed(error);

    const Solid *body = assembler.solid("A"), *marks = assembler.solid("SCUFFS");
    if (marks) {
        out.extras.marks_on_body = marks_on_body(*marks, *body);
        if (!marks->parts.empty()) out.extras.marks_picture = builder.add_texture(marks->parts.front().picture);
    }
    core::Result<world::AssetLibrary> assets = builder.finish();
    if (!assets) return failed(assets.error());

    out.car.name = name;                                // CHALLENGE has no line of its own in the list, only the name of its folder
    out.car.assets = std::move(*assets);
    const auto worn = std::find_if(out.car.skins.begin(), out.car.skins.end(), [&](const world::CarSkin &s) { return s.number == skin->number; });
    dress_materials(out.car.assets, *book, worn->look);

    CarMarkers markers = read_markers(*models->bytes, *car, body->pivot.origin);
    out.car.lights = std::move(markers.lights);
    out.car.emitters = std::move(markers.emitters);
    out.car.damage = std::move(*damage);
    out.car.bounds = body->bounds;
    out.car.facts = facts_of(loading, *car);
    for (std::size_t w = 0; w < out.car.wheels.size(); ++w) {
        const CarWheelRecord &from = car->wheels[w];
        out.car.wheels[w] = {from.position, from.radius, from.width, from.position.y < 0 ? -from.side_shift : from.side_shift};
    }

    out.extras.shadow_outline = read_shadow_outline(*models->bytes, *car);
    out.extras.replaced_pictures = surfaces.replaced().pictures;
    out.extras.replaced_lights = surfaces.replaced().lights;
    out.extras.unknown_markers = markers.unknown;
    out.extras.same_places = assembler.same_places();
    out.extras.raised_marks = assembler.raised_marks();
    for (int w = 0; w < kWindows; ++w)
        out.extras.has_window[static_cast<std::size_t>(w)] = std::any_of(body->parts.begin(), body->parts.end(), [&](const Part &part) {
            return surfaces.slot_of(part.picture) == window_slot(w);
        });
    return out;
}

core::Result<world::CarModel> load_car(Loading &loading, std::string_view name)
{
    core::Result<ImportedCar> car = import_car(loading, name);
    if (!car) return core::Error{car.error()};
    return std::move(car->car);
}

} // namespace disc
