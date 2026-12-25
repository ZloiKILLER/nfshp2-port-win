// The people who sit in the cars: their models on bones, their clothes and faces, and how they move. The same for all cars; a car says
// where they sit (CarFacts::driver_offset). Traffic has none.
#pragma once
#include <string>
#include <vector>

#include "core/result.h"
#include "import/loading.h"
#include "world/assets.h"
#include "world/instance.h"

namespace disc {

struct Bone {
    std::string name;
    int parent = -1;                    // always an earlier one; -1: the first
    core::Vec3 offset;                  // from the parent's place, in the parent's axes
    core::Affine to_bone;               // from the model's space at rest to the bone's own
};

struct BoneMotion {
    std::string name;
    int frames = 0;
    float frames_per_second = 30;
    int bones = 0;
    std::vector<core::Vec4> turns;      // unit quaternions x y z w, all frames of the first bone, then of the next
    std::vector<core::Vec3> places;     // of the whole figure, by frame
};

struct BonedModel {
    world::ModelId model;
    // Mesh::bones counts through these. Not always the same for both models of a figure: one woman lacks a finger's bone, and as the
    // game goes by numbers alone, the bones after it take the turns of their neighbours. It is left so.
    std::vector<Bone> bones;
};

struct Figure {                         // one build of person, three models of it
    std::string name;
    BonedModel close;                   // car select and the scene before a race
    BonedModel moving;                  // in a race
    world::ModelId still;               // without bones, sits and holds the wheel
};

struct Person {
    int number = 0;                     // the game's
    std::string name;
    int figure = 0;                     // Drivers::figures
    world::InstanceLook look;           // slot skin: the clothes, skin_second: the face
};

struct Drivers {
    world::AssetLibrary assets;
    std::vector<Figure> figures;
    std::vector<Person> people;
    std::vector<BoneMotion> motions;
};

core::Result<Drivers> load_drivers(Loading &loading);

// What moves the vertices of each bone in the frame: from the model's space to the space of the seat. The frame is taken whole, as the
// game does; past the last one it is the first.
std::vector<core::Affine> pose(const std::vector<Bone> &bones, const BoneMotion &motion, float frame);

} // namespace disc
