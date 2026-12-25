// Turns the kinds of scenery things into models, each kind once.
#pragma once
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "import/common/library_builder.h"
#include "import/world/scenery_file.h"
#include "import/world/track_report.h"

namespace disc {

class ModelMaker {
public:
    ModelMaker(LibraryBuilder &builder, std::vector<Solid> &solids, std::vector<Solid> &shared, TrackReport &report);

    // The model stands in the world as it is: its points are taken back to `origin`, so that it can be placed like all others.
    // False: it was asked for at another place before.
    bool stands_at(core::NameHash model, core::Vec3 origin);
    std::optional<core::Vec3> origin_of(core::NameHash model) const;   // what stands_at has kept for it

    world::ModelId model_of(const SceneryKind &kind);                  // invalid: no file has any model of it
    bool starts_anywhere(const SceneryKind &kind) const;               // Solid::starts_anywhere of the model it shows first
    world::ModelId sky_model(core::NameHash name);                     // invalid: there is none
    // Whether the two, standing in one place, are one shape (2 cm) in different pictures with nothing to see through: only one can show.
    bool same_shape_other_pictures(const SceneryKind &a, const SceneryKind &b) const;

private:
    using Pages = std::vector<Solid *>;                 // more than one: a flip book

    const Pages &pages_of(core::NameHash model) const;
    const Solid *still_solid(const SceneryKind &kind) const;           // the only model of a kind that neither moves nor turns nor can be seen through
    world::MeshId mesh_of(Solid &solid, const MeshWish &wish);
    void add_motion(world::Model &model, const Solid &solid);
    void note_missing(core::NameHash name);

    LibraryBuilder &builder_;
    TrackReport &report_;
    std::unordered_map<std::uint32_t, Pages> solids_;
    std::unordered_map<std::uint32_t, core::Vec3> origins_;
    std::unordered_map<const Solid *, world::MeshId> meshes_;
    std::map<SceneryKind, world::ModelId> models_;
};

} // namespace disc
