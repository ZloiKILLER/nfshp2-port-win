// Puts a car together of the models in its files: which of them are one part seen from far and near, and where each part sits.
#pragma once
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "import/car/car_list.h"
#include "import/car/same_place.h"
#include "import/car/surfaces.h"
#include "import/common/library_builder.h"
#include "world/car.h"

namespace disc {

class CarAssembler {
public:
    CarAssembler(LibraryBuilder &builder, CarSurfaces &surfaces, const CarRecord &car, const std::vector<Solid> &models, const std::vector<Solid> &dashboard,
                 const std::vector<world::DamageModel> &damage);

    // Bodies, wheels, brakes, mirrors, plates, wipers, marks, dashboard. Null and an error's text if a car lacks a body or a wheel.
    std::string assemble(std::vector<world::CarPart> &parts);

    const Solid *solid(std::string_view ending) const;                  // <the models' name>_<ending>, as it is in the file
    SamePlace same_places() const { return same_places_; }
    int raised_marks() const { return raised_marks_; }

private:
    struct Level {
        const Solid *solid;
        float smallest_size;
        bool far_body = false;
    };
    world::ModelId model_of(const std::vector<Level> &levels);          // each asked for once
    world::MeshId mesh_of(const Level &level);
    void add(world::CarPartKind kind, int place, world::ModelId model, const core::Affine &rest, const Solid *dents = nullptr);

    std::string add_bodies();
    std::string add_wheels();
    void add_small_parts();
    void add_marks();
    void add_dashboard();

    LibraryBuilder &builder_;
    CarSurfaces &surfaces_;
    const CarRecord &car_;
    const std::vector<world::DamageModel> &damage_;
    std::unordered_map<std::uint32_t, const Solid *> solids_;
    std::unordered_map<std::uint32_t, world::MeshId> meshes_;
    std::unordered_map<std::uint32_t, world::ModelId> models_;
    std::vector<world::CarPart> *parts_ = nullptr;
    Solid first_body_;                                                  // as it is drawn
    SamePlace same_places_;
    int raised_marks_ = 0;
};

} // namespace disc
