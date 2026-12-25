// The pictures and paints a car can wear, and its materials made to show the first of them.
#pragma once
#include "import/car/car_extras.h"
#include "import/car/car_list.h"
#include "import/car/surfaces.h"
#include "import/common/library_builder.h"

namespace disc {

// Skins, lamps, windows, shadows: notes their pictures in the builder. Call it before builder.finish(). The text of an error, or none.
std::string add_looks(LibraryBuilder &builder, const SurfaceBook &book, const CarSurfaces &surfaces, const CarList &list, const CarRecord &car, CarLightKit kit,
                      ImportedCar &out);

// After finish(): materials with a slot show the first skin's picture there, windows become glass and are drawn after what is opaque.
void dress_materials(world::AssetLibrary &assets, const SurfaceBook &book, const world::InstanceLook &first);

} // namespace disc
