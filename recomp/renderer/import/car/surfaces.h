// The pictures and light materials a car's models may name, and what they name put right for the common builder: which picture is set by
// a slot, what is painted, what is a gloss map.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/result.h"
#include "import/car/car_list.h"
#include "import/common/light_materials.h"
#include "import/common/solid_file.h"
#include "import/common/texture_file.h"
#include "import/loading.h"
#include "world/material.h"

namespace disc {

// What all cars share.
class SurfaceBook {
public:
    static core::Result<SurfaceBook> read(Loading &loading);
    const PictureRecord *picture(core::NameHash name) const;            // null: on no part of the disc a car can reach
    const LightMaterial *light(core::NameHash name) const;

    static constexpr const char *kPictureFiles[] = {"CARS/TEXTURES.tex", "GLOBAL/GLOBALB.BUN"};    // looked through in this order
    static constexpr const char *kLightFile = "GLOBAL/GLOBALB.BUN";

private:
    std::vector<TextureFile> files_;
    std::unordered_map<std::uint32_t, LightMaterial> lights_;
};

using SlotPictures = std::array<core::NameHash, world::kTextureSlotCount>;       // by TextureSlot; none: the car has nothing there

class CarSurfaces {
public:
    CarSurfaces(const SurfaceBook &book, const CarRecord &car, const SkinRecord &first_skin);

    // `far_body`: the third and fourth body of a car show the smaller second picture of a skin.
    void put_right(Solid &solid, bool far_body);
    world::TextureSlot slot_of(core::NameHash picture) const;           // for a solid that was put right
    SlotPictures pictures_of(int skin_number) const;
    bool see_through(const Part &part) const;                           // the same

    // What the disc names and does not have. The game shows its default picture and its default light for them, and so do we.
    struct Replaced {
        std::vector<core::NameHash> pictures, lights;
    };
    const Replaced &replaced() const { return replaced_; }

private:
    core::NameHash own(std::string_view ending) const;                  // <the models' name>_<ending>
    const PictureRecord *shown_on(const Part &part) const;
    core::NameHash first_there(std::initializer_list<core::NameHash> names) const;

    const SurfaceBook &book_;
    const CarRecord &car_;
    core::NameHash paint_;
    std::unordered_map<std::uint32_t, world::TextureSlot> slots_;
    SlotPictures shown_;                                                // of the first skin
    Replaced replaced_;
};

} // namespace disc
