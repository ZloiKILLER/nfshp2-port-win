// Makes one closed AssetLibrary of solids and the pictures and light materials they name. Both the track's and the car's importer use it.
//
//   LibraryBuilder builder(loading, "track 11");
//   builder.add_pictures("TRACKS/TEX11TRACK.tex"); ...          looked through in this order
//   builder.add_light_materials("GLOBAL/GLOBALB.BUN");
//   MeshId mesh = builder.add_mesh(solid, {});                  gives ids at once; pictures are only noted
//   auto library = builder.finish();                            unpacks the noted pictures on all threads
//
// What the disc names and no file has, or nobody can read, is an error of finish(), with all names, or is told to the loading
// (use_stand_ins): nothing is replaced quietly.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/result.h"
#include "import/common/light_materials.h"
#include "import/common/picture_levels.h"
#include "import/common/solid_file.h"
#include "import/common/texture_file.h"
#include "import/loading.h"
#include "world/assets.h"

namespace disc {

struct MeshWish {
    bool keep_file_order = false;       // a car's body: damage keys count the file's vertices. Else equal vertices become one
    bool sky = false;                   // its materials are MaterialClass::sky
    // Pictures that are set when an object is made (a car's skin): the slot for the picture's name. Such a picture may be missing.
    std::function<world::TextureSlot(core::NameHash)> slot_of;
    std::function<bool(const Part &)> wants;            // parts to leave out; empty: all but the hidden ones
};

class LibraryBuilder {
public:
    LibraryBuilder(Loading &loading, std::string name);

    core::Result<bool> add_pictures(std::string_view file);
    core::Result<bool> add_light_materials(std::string_view file);
    void use_menu_light_materials(bool on) { menu_ = on; }
    // surface_rule.h decides every material's class; what it does not know is trouble. Whether a picture's alpha is a
    // gloss map is then taken from the picture's record, as the game does (the parts themselves never say so), and a road gets the
    // picture of its shine. Off, all this is as if the rule were not there.
    void use_surface_rule(bool on) { rule_ = on; }
    // On: what there is trouble with is told to the loading and something else is shown, so that a track somebody changed is there all the
    // same. A mesh's picture that no file has is no trouble then: the game shows its DEFAULTTEXTURE instead, and so does the library;
    // stand_ins() names them. Off, all this is an error of finish().
    void use_stand_ins(bool on) { stand_in_ = on; }
    const std::vector<core::NameHash> &stand_ins() const { return stand_ins_; }

    world::MeshId add_mesh(const Solid &solid, const MeshWish &wish);
    world::TextureId add_texture(core::NameHash picture);              // one that no mesh names (a skin); invalid and noted if there is none
    world::TextureId add_texture_of(std::string_view file, core::NameHash picture);          // the one of a file that is not looked through for others; invalid if it has none
    bool has_picture(core::NameHash picture) const { return find(picture).record != nullptr; }
    const PictureRecord *picture_record(core::NameHash picture) const { return find(picture).record; }          // null if there is none
    world::ModelId add_model(world::Model model);

    const world::AssetLibrary &so_far() const { return library_; }     // textures have no pixels yet
    core::Result<world::AssetLibrary> finish();

private:
    struct Picture {
        const TextureFile *file = nullptr;
        const PictureRecord *record = nullptr;
        const PictureRecord *surface = nullptr;         // whose way of lying on a surface it takes: its own, or that of the one it follows
    };
    using MaterialKey = std::tuple<std::uint32_t, std::uint32_t, unsigned>;                // picture, light material, how it is drawn

    Picture find(core::NameHash picture) const;
    world::TextureId add_texture(core::NameHash picture, const PictureRecord *surface);          // surface: null for its own
    void add_change(world::Material &material, const PictureChange &change, const PictureRecord &own);
    world::MaterialId material_of(const Part &part, const MeshWish &wish);
    world::LevelRule levels_of(const Part &part) const;
    const world::SurfaceLight &surface_light(core::NameHash name);
    void apply_surface_rule(world::Material &material, const PictureRecord &picture, const Part &part, bool sky);
    std::vector<AlphaUse> uses_of_alpha() const;
    void add_pictures_between();
    void trouble(std::string what);

    Loading &loading_;
    world::AssetLibrary library_;
    std::vector<std::unique_ptr<TextureFile>> files_;
    std::vector<std::unique_ptr<TextureFile>> other_files_;            // of add_texture_of
    std::unordered_map<std::uint32_t, LightMaterial> light_materials_;
    std::map<std::pair<std::uint32_t, unsigned>, world::TextureId> textures_;              // by picture and how it lies
    std::vector<Picture> wanted_;                       // by texture
    std::map<MaterialKey, world::MaterialId> materials_;
    std::vector<std::string> missing_;
    bool menu_ = false;
    bool rule_ = false;
    bool stand_in_ = false;
    std::vector<core::NameHash> stand_ins_;
};

} // namespace disc
