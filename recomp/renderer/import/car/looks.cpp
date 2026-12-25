#include "import/car/looks.h"

#include <algorithm>
#include <format>

#include "import/car/car_tables.h"
#include "import/common/surface_rule.h"

namespace disc {
namespace {

using world::TextureSlot;

constexpr core::NameHash kWindow = core::name_hash("WINDOW");

bool is_window(TextureSlot slot) { return slot >= window_slot(0) && slot <= window_slot(kWindows - 1); }

// The opaque submeshes first, their indices one after another in the new order.
void sort_submeshes(world::Mesh &mesh, const std::vector<world::Material> &materials)
{
    auto opaque = [&](const world::Submesh &s) { return !world::is_blended(materials[s.material.index].kind); };
    if (std::is_partitioned(mesh.submeshes.begin(), mesh.submeshes.end(), opaque)) return;
    std::stable_partition(mesh.submeshes.begin(), mesh.submeshes.end(), opaque);
    std::vector<std::uint32_t> indices;
    indices.reserve(mesh.indices.size());
    for (world::Submesh &s : mesh.submeshes) {
        const auto from = mesh.indices.begin() + s.first_index;
        s.first_index = static_cast<std::uint32_t>(indices.size());
        indices.insert(indices.end(), from, from + s.index_count);
    }
    mesh.indices = std::move(indices);
}

} // namespace

std::string add_looks(LibraryBuilder &builder, const SurfaceBook &book, const CarSurfaces &surfaces, const CarList &list, const CarRecord &car, CarLightKit kit,
                      ImportedCar &out)
{
    auto own = [&](std::string_view ending) { return core::name_hash(std::format("{}_{}", car.models, ending)); };
    auto if_there = [&](core::NameHash name) { return builder.has_picture(name) ? builder.add_texture(name) : world::TextureId{}; };

    for (const SkinRecord &skin : list.skins) {
        if (skin.car != car.number) continue;
        const LightMaterial *paint = book.light(skin.paint);
        if (!paint) paint = book.light(kDefaultLightMaterial);
        if (!paint) return "there is no default light material";
        world::CarSkin to;
        to.number = skin.number;
        to.paint = paint->name;
        to.look.has_paint = true;
        to.look.paint = kit == CarLightKit::showroom ? paint->menu : paint->race;
        const SlotPictures pictures = surfaces.pictures_of(skin.number);
        if (!pictures[static_cast<std::size_t>(TextureSlot::skin)].valid()) return std::format("its skin {} has no picture", skin.number);
        for (std::size_t slot = 0; slot < pictures.size(); ++slot)
            if (pictures[slot].valid()) to.look.textures[slot].texture = builder.add_texture(pictures[slot]);
        out.car.skins.push_back(std::move(to));
    }

    for (const auto &[slots, name] : {std::pair{std::array{TextureSlot::headlight_left, TextureSlot::headlight_right}, "HEADLIGHT"},
                                      std::pair{std::array{TextureSlot::brakelight_left, TextureSlot::brakelight_right}, "BRAKELIGHT"}}) {
        const std::string base = name;
        if (!builder.has_picture(own(base))) continue;  // painted on the skin
        const world::TextureId off = builder.add_texture(own(base)), on = if_there(own(base + "_ON")), broken = if_there(own(base + "_DAMAGE0"));
        for (TextureSlot slot : slots) out.car.lamps.push_back({slot, {off, on.valid() ? on : off, broken.valid() ? broken : off}});
    }

    CarExtras &extras = out.extras;
    constexpr const char *kStates[] = {"WINDOW", "WINDOW_DAMAGE0", "WINDOW_DAMAGE1", "WINDOW_DAMAGE2"};
    for (std::size_t i = 0; i < extras.window_pictures.size(); ++i) extras.window_pictures[i] = builder.add_texture(core::name_hash(kStates[i]));
    const auto whole = cars_with_unbreakable_windows();
    extras.windows_break = std::find(whole.begin(), whole.end(), car.number) == whole.end();

    out.car.shadow_texture = if_there(own("SHADOWIG"));
    extras.showroom_shadow_picture = if_there(own("SHADOWFE"));
    extras.shadow_edge_picture = if_there(core::name_hash("SHADOWRAMP"));
    return {};
}

void dress_materials(world::AssetLibrary &assets, const SurfaceBook &book, const world::InstanceLook &first)
{
    const PictureRecord *window = book.picture(kWindow);
    for (world::Material &m : assets.materials) {
        if (m.slot == TextureSlot::none) continue;
        const world::TextureId texture = first.textures[static_cast<std::size_t>(m.slot)].texture;
        if (texture.valid()) m.texture = texture;
        if (texture.valid()) m.name = assets.name + "/" + assets[texture].name;
        if (!is_window(m.slot) || !window) continue;
        m.kind = world::MaterialClass::glass;
        m.sorted = window->sorted;
        m.writes_depth = window->writes_depth;
        m.order = draw_order(window->order, window->sorted);
        m.alpha_cut = 0;
    }
    for (world::Mesh &mesh : assets.meshes) sort_submeshes(mesh, assets.materials);
}

} // namespace disc
