// A camera that flies where the player wants.
#pragma once
#include <algorithm>

#include "app/controls.h"
#include "core/math.h"
#include "world/camera.h"

namespace app {

struct CameraPlace {
    core::Vec3 position;
    float heading = 0;                                  // radians; 0 looks along x and grows to the left
    float pitch = 0;                                    // up positive
    float fov_y = 0;                                    // 0: the usual one
};
world::Camera camera_at(const CameraPlace &place, float far_distance);
CameraPlace place_of(const world::Camera &camera);

class FreeCamera {
public:
    void put(const CameraPlace &place);                 // a jump
    void step(const Wishes &wishes, double seconds);    // one world step
    // In the step just made something carried the camera too: a place it flies along with moved, and turned about itself.
    void carry(core::Vec3 centre_before, core::Vec3 centre_now, float turned);
    void lift_to(float height) { current_.position.z = std::max(current_.position.z, height); }

    const CameraPlace &previous() const { return previous_; }
    const CameraPlace &current() const { return current_; }
    bool jumped() const { return jumped_; }             // in the last step
    float speed() const { return speed_; }              // metres a second, without Shift
    void set_speed(float metres_a_second);

private:
    CameraPlace previous_, current_;
    core::Vec3 velocity_;
    float speed_ = 15;
    bool jumped_ = true, put_ = true;
};

} // namespace app
