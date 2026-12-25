#include "import/car/surfaces.h"

#include <algorithm>
#include <format>

#include "import/car/car_tables.h"
#include "import/car/slots.h"

namespace disc {
namespace {

using world::TextureSlot;

constexpr core::NameHash kPainted = core::name_hash("CARSKIN");                 // the light material of what a skin paints
constexpr core::NameHash kDefaultPicture = core::name_hash("DEFAULTTEXTURE");
constexpr core::NameHash kWindow = core::name_hash("WINDOW");
constexpr std::size_t kFirstWindow = 8;                                         // in breakables()

std::size_t place(TextureSlot slot) { return static_cast<std::size_t>(slot); }

void note(std::vector<core::NameHash> &list, core::NameHash name)
{
    if (std::find(list.begin(), list.end(), name) == list.end()) list.push_back(name);
}

} // namespace

core::Result<SurfaceBook> SurfaceBook::read(Loading &loading)
{
    SurfaceBook book;
    for (const char *file : kPictureFiles) {
        core::Result<TextureFile> read = read_texture_file(loading, file);
        if (!read) return core::Error{read.error()};
        book.files_.push_back(std::move(*read));
    }
    const auto bytes = loading.file(kLightFile);
    if (!bytes) return core::Error{bytes.error()};
    core::Result<std::vector<LightMaterial>> lights = read_light_materials(**bytes);
    if (!lights) return core::Error{lights.error()};
    for (LightMaterial &m : *lights) book.lights_.emplace(m.hash.value, std::move(m));
    return book;
}

const PictureRecord *SurfaceBook::picture(core::NameHash name) const
{
    for (const TextureFile &file : files_)
        if (const PictureRecord *found = file.find(name)) return found;
    return nullptr;
}

const LightMaterial *SurfaceBook::light(core::NameHash name) const
{
    const auto at = lights_.find(name.value);
    return at == lights_.end() ? nullptr : &at->second;
}

CarSurfaces::CarSurfaces(const SurfaceBook &book, const CarRecord &car, const SkinRecord &first_skin) : book_(book), car_(car), paint_(first_skin.paint)
{
    using enum TextureSlot;
    const std::pair<const char *, TextureSlot> own_slots[] = {
        {"SKIN1", skin},
        {"SKIN1B", skin_second},
        {"SKIN1 UNPAINTED", kUnpaintedSkin},                            // names of our own: put_right gives them
        {"SKIN1B UNPAINTED", kUnpaintedSkinSecond},
        {"DASHSKIN1", dashboard},
        {"HEADLIGHT_LEFT", headlight_left},
        {"HEADLIGHT_RIGHT", headlight_right},
        {"BRAKELIGHT_LEFT", brakelight_left},
        {"BRAKELIGHT_RIGHT", brakelight_right},
        {"TIRE", tyre},
        {"WHEEL_BLUR", tyre_blur},
        {"LICENSE_PLATE", licence_plate},
    };
    for (const auto &[ending, slot] : own_slots) slots_.emplace(own(ending).value, slot);
    for (int w = 0; w < kWindows; ++w) slots_.emplace(core::name_hash(breakables()[kFirstWindow + static_cast<std::size_t>(w)].name).value, window_slot(w));
    shown_ = pictures_of(first_skin.number);
}

core::NameHash CarSurfaces::own(std::string_view ending) const { return core::name_hash(std::format("{}_{}", car_.models, ending)); }

core::NameHash CarSurfaces::first_there(std::initializer_list<core::NameHash> names) const
{
    const auto at = std::find_if(names.begin(), names.end(), [&](core::NameHash n) { return book_.picture(n) != nullptr; });
    return at == names.end() ? core::NameHash{} : *at;
}

TextureSlot CarSurfaces::slot_of(core::NameHash picture) const
{
    const auto at = slots_.find(picture.value);
    return at == slots_.end() ? TextureSlot::none : at->second;
}

const PictureRecord *CarSurfaces::shown_on(const Part &part) const
{
    const TextureSlot slot = slot_of(part.picture);
    return book_.picture(slot == TextureSlot::none ? part.picture : shown_[place(slot)]);
}

bool CarSurfaces::see_through(const Part &part) const
{
    const PictureRecord *shown = shown_on(part);
    return shown && shown->blend != BlendWord::opaque;
}

SlotPictures CarSurfaces::pictures_of(int number) const
{
    using enum TextureSlot;
    SlotPictures p;
    p[place(skin)] = p[place(kUnpaintedSkin)] = first_there({own(std::format("SKIN{}", number))});
    p[place(skin_second)] = p[place(kUnpaintedSkinSecond)] = first_there({own(std::format("SKIN{}B", number))});
    p[place(dashboard)] = first_there({own(std::format("DASHSKIN{}", number)), own("DASHSKIN1")});
    p[place(headlight_left)] = p[place(headlight_right)] = first_there({own("HEADLIGHT")});
    p[place(brakelight_left)] = p[place(brakelight_right)] = first_there({own("BRAKELIGHT")});
    p[place(tyre)] = first_there({core::name_hash(car_.name + "_TIRE"), own("TIRE")});
    p[place(tyre_blur)] = first_there({core::name_hash(car_.name + "_WHEEL_BLUR"), own("WHEEL_BLUR")});
    p[place(licence_plate)] = first_there({own("LICENSE_PLATE")});
    for (int w = 0; w < kWindows; ++w) p[place(window_slot(w))] = first_there({kWindow});
    return p;
}

void CarSurfaces::put_right(Solid &solid, bool far_body)
{
    const core::NameHash skin = own("SKIN1"), second = own("SKIN1B");
    for (Part &part : solid.parts) {
        if (far_body && part.picture == skin && car_.use != world::CarUse::traffic) part.picture = second;

        const bool painted = part.light_material == kPainted;
        if (painted) part.light_material = paint_;
        else if (part.light_material.valid() && !book_.light(part.light_material)) {
            note(replaced_.lights, part.light_material);
            part.light_material = kDefaultLightMaterial;
        }
        if (!painted && part.picture == skin) part.picture = own("SKIN1 UNPAINTED");
        if (!painted && part.picture == second) part.picture = own("SKIN1B UNPAINTED");

        if (slot_of(part.picture) == TextureSlot::none && part.picture.valid() && !book_.picture(part.picture)) {
            note(replaced_.pictures, part.picture);
            part.picture = kDefaultPicture;
        }
        const PictureRecord *shown = shown_on(part);
        part.gloss = shown && shown->gloss_in_alpha;    // the disc says it of the picture, not of the part
    }
}

} // namespace disc
