// Where the things the game draws were a step before. It says only where each is now; what was the same thing is found again here.
#pragma once
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "world/camera.h"

namespace app {

inline constexpr std::uint32_t kRemembered = 8;         // steps: a car that blinks is there every other one
inline constexpr float kLeap = 12;                      // metres in a step: it was put there

struct Before {
    core::Affine place;
    bool jumped = false;                                // it was put where it is now: `place` is that too
};
// last: where it was drawn last, `ago` steps before this one (1: in the step before; 0: it is not known).
Before place_before(const core::Affine &last, std::uint32_t ago, const core::Affine &now);

// Whose eye a view is seen by in a step.
struct Eye {
    std::uint32_t camera = 0;                           // the game's own
    int seat = 0;                                       // which of its places on the car it has: behind it, in it, on its hood
    world::Camera at;
    std::uint32_t mover = 0;                            // what moves that camera: the player's own, one of a scene's, one of a zone
    bool new_mover = false;                             // made since the step before, where another one may have been
    bool takes_over = false;                            // a zone's: it sets out from where the camera is, and is left the same way
};
// Whether what `now` sees is the next picture of what `before` saw a step ago, and not another view.
bool goes_on(const Eye &before, const Eye &now);

// The cars. One may be drawn at two places in a step: a scene of the two players' screen shows it elsewhere to one of them.
class CarPlaces {
public:
    struct Place {
        int slot = 0;                                   // which of the car's places; 0 for nearly all
        core::Affine previous, current;
        bool jumped = false;
        std::uint32_t step = 0;                         // when it was drawn last
    };
    // The car is drawn there in this step. The same place in the same step, in another view, is the same one.
    const Place &drawn(std::uint32_t car, const core::Affine &now, std::uint32_t step);
    bool at_several(std::uint32_t car, std::uint32_t step) const;       // more than one place in this step or, if it blinks, the one before
    void forget_old(std::uint32_t step);

private:
    std::unordered_map<std::uint32_t, std::vector<Place>> cars_;
};

// Things of one kind (the wheels of a car, a track's cones): which of the last steps' is which of this one's.
class KindPlaces {
public:
    struct Place {
        std::uint64_t id = 0;                           // of the thing, for its owner's use
        std::uint32_t body = 0;
        core::Affine at, local;                         // in the world, and on what carries it
        float spin = 0;
        std::uint32_t step = 0;
        bool steady = false;                            // its body was the same in two steps
    };
    // body: what the game draws it with, the same from step to step for most; local: where it is now. Null: it was not there. The caller
    // writes the place anew, with this step.
    Place *find(std::uint32_t body, core::Vec3 local, std::uint32_t step);
    void add(const Place &place);
    bool empty_at(std::uint32_t step);                  // forgets the old ones

private:
    std::vector<Place> places_;
};

// Strips of a picture the game makes anew each step at places that move (the line that runs ahead along the road).
class StripPlaces {
public:
    void begin_step();
    // Where the corners of the strip were in the step before, by the order in which those of its kind come; its own places if it was not there.
    std::vector<core::Vec3> before(std::uint64_t kind, std::span<const core::Vec3> now);

private:
    using Strips = std::unordered_map<std::uint64_t, std::vector<std::vector<core::Vec3>>>;
    Strips last_, now_;
};

} // namespace app
