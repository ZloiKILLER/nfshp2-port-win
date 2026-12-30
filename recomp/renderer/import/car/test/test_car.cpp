// Converts every car of the game's list and checks what came out against the list and against itself. The table it prints is for a person.
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <string>

#include "core/testing.h"
#include "import/car/car_extras.h"
#include "import/car/car_list.h"
#include "import/car/car_tables.h"
#include "import/car/damage.h"
#include "import/cars.h"

void test_drivers(disc::Loading &loading);

namespace {

using core::Vec3;
using world::CarPartKind;

int g_said = 0;
bool expect(bool holds, const std::string &car, const std::string &what)
{
    if (!holds && ++g_said <= 40) std::printf("  %s: %s\n", car.c_str(), what.c_str());
    return CHECK(holds);
}

struct Worst {                                          // the largest of a difference over all cars, and whose it is
    float value = 0;
    std::string car;
    void add(float v, const std::string &name)
    {
        if (v > value) value = v, car = name;
    }
};
struct Sizes {
    Worst wheel_radius, wheel_width, length, width, height;
};
Sizes g_sizes, g_traffic_sizes;                         // the list gives all traffic one size: a van's, and a bus's
std::map<int, int> g_classes;
int g_blurs = 0;
std::set<std::uint32_t> g_no_picture, g_no_light;
int g_cut = 0;
float g_least_inward = 1;

const world::Mesh &nearest(const world::CarModel &car, const world::CarPart &part) { return car.assets[car.assets[part.model].lods.front().mesh]; }

void check_library(const world::AssetLibrary &a, const std::string &name)
{
    for (const world::Material &m : a.materials) {
        ++g_classes[static_cast<int>(m.kind)];
        g_cut += m.alpha_cut > 0;
        expect(m.texture.valid() && m.texture.index < a.textures.size(), name, "no texture: " + m.name);
        expect(m.layer == 0, name, "lies on another surface: " + m.name);
        expect(!world::is_blended(m.kind) || !m.writes_depth, name, "blended and writes depth: " + m.name);
        expect(m.kind != world::MaterialClass::sky && m.kind != world::MaterialClass::road, name, "no surface of a car: " + m.name);
        // the disc over a turning wheel: the game lays no reflection on it, and glass is given as much as its light says, however clear it is
        if (m.slot == world::TextureSlot::tyre_blur) ++g_blurs, expect(m.light.reflection_low == 0 && m.light.reflection_high == 0, name, "reflects: " + m.name);
    }
    for (const world::Texture &t : a.textures) expect(t.width > 0 && !t.rgba.empty(), name, "empty texture " + t.name);
    for (const world::Mesh &mesh : a.meshes) {
        std::size_t indices = 0;
        bool blended = false, in_order = true;
        for (const world::Submesh &s : mesh.submeshes) {
            in_order = in_order && s.first_index == indices && (world::is_blended(a[s.material].kind) || !blended);
            blended = blended || world::is_blended(a[s.material].kind);
            indices += s.index_count;
            for (std::uint32_t i = 0; i < s.index_count; ++i) {
                const std::uint32_t v = mesh.indices[s.first_index + i];
                in_order = in_order && v >= s.first_vertex && v < s.first_vertex + s.vertex_count;
            }
        }
        expect(in_order && indices == mesh.indices.size() && !mesh.submeshes.empty(), name, "submeshes of " + mesh.name);
    }
}

void check_parts(const disc::ImportedCar &c, const disc::CarRecord &record)
{
    const world::CarModel &car = c.car;
    const bool traffic = record.use == world::CarUse::traffic;
    Sizes &sizes = traffic ? g_traffic_sizes : g_sizes;
    std::map<CarPartKind, int> count;
    for (const world::CarPart &part : car.parts) ++count[part.kind];
    expect(count[CarPartKind::body] == 1 && count[CarPartKind::wheel] == 4, car.name, "one body and four wheels");
    if (record.use == world::CarUse::racing) {
        expect(count[CarPartKind::side_mirror] == 2 && count[CarPartKind::brake] == 4 && count[CarPartKind::wheel_blur] == 4 && count[CarPartKind::scuffs] == 1,
               car.name, "mirrors, brakes, blurred wheels, marks");
        expect(count[CarPartKind::dashboard] == (record.has_dashboard ? 1 : 0) && count[CarPartKind::steering_wheel] == count[CarPartKind::dashboard] &&
                   count[CarPartKind::speedometer_needle] == count[CarPartKind::dashboard] && count[CarPartKind::tachometer_needle] == count[CarPartKind::dashboard],
               car.name, "dashboard");
    }
    for (const world::CarPart &part : car.parts) {
        const world::Mesh &mesh = nearest(car, part);
        const core::Aabb box = core::transformed(mesh.bounds, part.rest);
        if (part.kind == CarPartKind::wheel) {
            const world::Wheel &wheel = car.wheels[static_cast<std::size_t>(part.place)];
            const Vec3 half = mesh.bounds.half_size();
            sizes.wheel_radius.add(std::abs(half.z - wheel.radius), car.name);
            sizes.wheel_width.add(std::abs(half.y * 2 - wheel.width), car.name);
            expect(traffic || (std::abs(half.z - wheel.radius) < 0.06f && std::abs(half.y * 2 - wheel.width) < 0.12f), car.name, "a wheel's size");
            expect((wheel.position.x > 0) == (part.place < 2) && (wheel.position.y > 0) == (part.place == 0 || part.place == 3), car.name, "a wheel's corner");
            const float out = std::abs(part.rest.origin.y) - std::abs(wheel.position.y);
            expect(core::testing::near(out, wheel.drawn_offset), car.name, "a wheel's shift");
        }
        if (part.kind == CarPartKind::side_mirror || part.kind == CarPartKind::licence_plate) {
            const Vec3 at = box.center();
            expect(at.x > car.bounds.low.x - 0.1f && at.x < car.bounds.high.x + 0.1f && std::abs(at.y) < car.bounds.high.y + 0.2f, car.name, mesh.name + " is off the car");
            if (part.kind == CarPartKind::side_mirror) expect((at.y > 0) == (part.place == 0), car.name, mesh.name + " is on the wrong side");
        }
        const auto &lods = car.assets[part.model].lods;
        for (std::size_t i = 1; i < lods.size(); ++i) expect(lods[i].smallest_size < lods[i - 1].smallest_size, car.name, "sizes of " + mesh.name);
    }
    const Vec3 size = car.bounds.half_size() * 2;
    sizes.length.add(std::abs(size.x - record.size.x), car.name);
    sizes.width.add(std::abs(size.y - record.size.y), car.name);
    sizes.height.add(std::abs(size.z - record.size.z), car.name);
    expect(traffic || (std::abs(size.x - record.size.x) < 0.5f && std::abs(size.y - record.size.y) < 0.3f && std::abs(size.z - record.size.z) < 0.7f), car.name,
           "the body's size");
}

void check_damage(const disc::ImportedCar &c)
{
    const world::CarModel &car = c.car;
    for (const world::DamageModel &d : car.damage) {
        const world::MeshId id = world::find_mesh(car.assets, d.hash);
        if (!expect(id.valid(), car.name, "damage of a model that is not there: " + d.name)) continue;
        const world::Mesh &mesh = car.assets[id];
        expect(mesh.keeps_file_order && mesh.vertices.size() == d.keys.size(), car.name, "damage keys of " + d.name);
        bool counted = true;
        for (std::size_t k = 0; k < d.keys.size(); ++k) counted = counted && d.keys[k].vertex == k;
        expect(counted, car.name, "damage keys in order");
        float inward = 0, outward = 0;                  // a body is pressed in, seldom out
        for (std::size_t k = 0; k < std::min(d.keys.size(), mesh.vertices.size()); ++k) {
            const Vec3 dent = disc::full_dent(d.keys[k].packed), from_middle = mesh.vertices[k].position - car.bounds.center();
            (core::dot(dent, core::normalize(from_middle)) < 0 ? inward : outward) += core::length(dent);
        }
        g_least_inward = std::min(g_least_inward, inward / std::max(inward + outward, 1e-6f));
        expect(inward > outward, car.name, "dents of " + d.name);
    }
    const auto scuffs = std::find_if(car.parts.begin(), car.parts.end(), [](const auto &p) { return p.kind == CarPartKind::scuffs; });
    if (car.facts.use != world::CarUse::traffic && car.parts.front().damage >= 0 && scuffs != car.parts.end()) {
        expect(scuffs->damage >= 0, car.name, "the marks do not dent");
        const auto &body = car.damage[static_cast<std::size_t>(car.parts.front().damage)].keys;
        const auto &marks = car.damage[static_cast<std::size_t>(scuffs->damage)].keys;
        const world::Mesh &body_mesh = nearest(car, car.parts.front()), &mark_mesh = nearest(car, *scuffs);
        int apart = 0, far = 0;
        for (const disc::MarkCorner &corner : c.extras.marks_on_body) {
            apart += core::length(disc::full_dent(body[corner.body_vertex].packed) - disc::full_dent(marks[corner.mark_vertex].packed)) > 1e-4f;
            far += core::length(body_mesh.vertices[corner.body_vertex].position - mark_mesh.vertices[corner.mark_vertex].position) > 0.01f;
        }
        expect(far == 0, car.name, "marks on another place of the body");
        if (apart) std::printf("  %s: %d of %d corners of the marks dent otherwise than the body\n", car.name.c_str(), apart, static_cast<int>(c.extras.marks_on_body.size()));
    }
}

// A mark's triangle whose corners all lie within half a coat of one body triangle's corners would fight with it.
int marks_in_body(const world::CarModel &car)
{
    const auto scuffs = std::find_if(car.parts.begin(), car.parts.end(), [](const auto &p) { return p.kind == CarPartKind::scuffs; });
    if (scuffs == car.parts.end()) return 0;
    const world::Mesh &marks = nearest(car, *scuffs), &body = nearest(car, car.parts.front());
    int count = 0;
    for (std::size_t i = 0; i < marks.indices.size(); i += 3) {
        const std::array<Vec3, 3> m{marks.vertices[marks.indices[i]].position, marks.vertices[marks.indices[i + 1]].position, marks.vertices[marks.indices[i + 2]].position};
        for (std::size_t b = 0; b < body.indices.size(); b += 3) {
            int close = 0;
            for (Vec3 p : m)
                for (std::size_t k = 0; k < 3; ++k)
                    if (core::length(body.vertices[body.indices[b + k]].position - p) < disc::kCoat * 0.5f) {
                        ++close;
                        break;
                    }
            if (close == 3) {
                ++count;
                break;
            }
        }
    }
    return count;
}

void check_looks(const disc::ImportedCar &c, const disc::CarList &list, const disc::CarRecord &record)
{
    const world::CarModel &car = c.car;
    const auto skins = std::count_if(list.skins.begin(), list.skins.end(), [&](const auto &s) { return s.car == record.number; });
    expect(!car.skins.empty() && static_cast<std::ptrdiff_t>(car.skins.size()) == skins, car.name, "skins");
    std::set<world::TextureSlot> used;
    bool painted = false;
    for (const world::Material &m : car.assets.materials) {
        if (m.slot != world::TextureSlot::none) used.insert(m.slot);
        painted = painted || (m.slot == world::TextureSlot::skin && m.kind == world::MaterialClass::paint && m.gloss_in_alpha);
    }
    expect(painted || record.use == world::CarUse::traffic, car.name, "no paint with a gloss map");
    for (const world::CarSkin &skin : car.skins)
        for (world::TextureSlot slot : used) {
            const world::TextureRef ref = skin.look.textures[static_cast<std::size_t>(slot)];
            expect(ref.texture.valid() && !ref.library.valid(), car.name, "skin " + std::to_string(skin.number) + " leaves slot " + std::to_string(static_cast<int>(slot)) + " empty");
        }
    for (const world::CarLampTextures &lamp : car.lamps)
        expect(lamp.textures[0].valid() && lamp.textures[1].valid() && lamp.textures[2].valid(), car.name, "a lamp");
    std::map<world::CarLightKind, int> lights;
    for (const world::CarLight &light : car.lights) {
        ++lights[light.kind];
        expect(core::testing::near(core::length(light.direction), 1), car.name, "the direction of " + light.name);
        const Vec3 p = light.position;
        expect(p.x > car.bounds.low.x - 0.3f && p.x < car.bounds.high.x + 0.3f && std::abs(p.y) < car.bounds.high.y + 0.3f && p.z < car.bounds.high.z + 0.5f, car.name,
               light.name + " is off the car");
    }
    const bool lids = record.models == "CORVETTE";      // its headlights lie under closed lids
    if (record.use == world::CarUse::racing) expect((lids || lights[world::CarLightKind::headlight] >= 2) && lights[world::CarLightKind::brakelight] >= 2, car.name, "lamps' glows");
    if (record.use == world::CarUse::cop) expect(lights[world::CarLightKind::cop_red] + lights[world::CarLightKind::cop_blue] > 0, car.name, "cop lights");
    expect(car.shadow_texture.valid(), car.name, "no shadow");
    for (Vec3 p : c.extras.shadow_outline)
        expect(p.x > car.bounds.low.x - 1 && p.x < car.bounds.high.x + 1 && std::abs(p.y) < car.bounds.high.y + 0.3f, car.name, "the shadow's outline");
}

const char *use_name(world::CarUse use) { return use == world::CarUse::cop ? "cop" : use == world::CarUse::traffic ? "traffic" : "racing"; }

void show(const disc::ImportedCar &c)
{
    const world::CarModel &car = c.car;
    std::size_t triangles = 0;
    for (const world::Mesh &m : car.assets.meshes) triangles += m.indices.size() / 3;
    std::printf("%-14s %-28s %-7s parts %2d skins %2d textures %2d materials %2d meshes %2d triangles %5d lights %2d dents %d marks on body %3d raised %4d | same place: out %3d up %2d left %d\n",
                car.name.c_str(), car.facts.full_name.c_str(), use_name(car.facts.use), static_cast<int>(car.parts.size()), static_cast<int>(car.skins.size()),
                static_cast<int>(car.assets.textures.size()), static_cast<int>(car.assets.materials.size()), static_cast<int>(car.assets.meshes.size()),
                static_cast<int>(triangles), static_cast<int>(car.lights.size()), static_cast<int>(car.damage.size()), static_cast<int>(c.extras.marks_on_body.size() / 3),
                c.extras.raised_marks, c.extras.same_places.left_out, c.extras.same_places.raised, c.extras.same_places.still);
}

} // namespace

int main()
{
    const core::FileTree data(TEST_DATA);
    core::JobPool jobs(4);
    disc::Loading loading(data, jobs);
    const auto folders = disc::list_cars(data);
    CHECK(folders.size() == 44);
    const auto file = loading.file("GLOBAL/GLOBALB.BUN");
    if (!CHECK(file.ok())) return core::testing::failures("import_car");
    const auto list = disc::read_car_list(**file);
    if (!CHECK(list.ok())) return core::testing::failures("import_car");
    CHECK(list->cars.size() == 64);
    for (const std::string &folder : folders) expect(disc::find_car(*list, folder) != nullptr, folder, "not in the list");

    int still = 0, in_body = 0;
    for (const disc::CarRecord &record : list->cars) {
        const auto car = disc::import_car(loading, record.name);
        if (!expect(car.ok(), record.name, car.error())) continue;
        show(*car);
        check_library(car->car.assets, record.name);
        check_parts(*car, record);
        check_damage(*car);
        check_looks(*car, *list, record);
        for (core::NameHash h : car->extras.replaced_pictures) g_no_picture.insert(h.value);
        for (core::NameHash h : car->extras.replaced_lights) g_no_light.insert(h.value);
        still += car->extras.same_places.still;
        const int fights = marks_in_body(car->car);
        in_body += fights;
        if (fights) std::printf("  %s: %d triangles of the marks lie in the body\n", record.name.c_str(), fights);
    }
    CHECK(g_blurs > 0);
    CHECK(in_body == 0);
    CHECK(still == 0);
    CHECK(g_no_picture == std::set<std::uint32_t>{core::name_hash("WIPER01").value});
    CHECK(disc::load_car(loading, "F50").ok());
    const auto challenge = disc::load_car(loading, "CHALLENGE");       // the list has it only as a folder
    CHECK(challenge.ok() && challenge->name == "CHALLENGE");
    CHECK(!disc::load_car(loading, "NO_SUCH_CAR").ok());
    test_drivers(loading);

    std::printf("materials by class (solid cutout road lit paint glass lerp add decal sky):");
    for (int k = 0; k < world::kMaterialClassCount; ++k) std::printf(" %d", g_classes[k]);
    std::printf("; with holes %d; unknown 0 (an unknown one is an error of import_car)\n", g_cut);
    std::printf("pictures the disc names and lacks: %d; light materials: %d\n", static_cast<int>(g_no_picture.size()), static_cast<int>(g_no_light.size()));
    std::printf("of all dents of a model at least %.0f%% go inward\n", static_cast<double>(g_least_inward * 100));
    for (const auto &[whose, sizes] : {std::pair{"racing and cops", &g_sizes}, std::pair{"traffic", &g_traffic_sizes}})
        for (const auto &[what, worst] : {std::pair{"wheel radius", &sizes->wheel_radius}, std::pair{"wheel width", &sizes->wheel_width},
                                          std::pair{"body length", &sizes->length}, std::pair{"body width", &sizes->width}, std::pair{"body height", &sizes->height}})
            std::printf("largest difference to the list, %s, %s: %.3f m (%s)\n", whose, what, static_cast<double>(worst->value), worst->car.c_str());
    return core::testing::failures("import_car");
}
