#include "app/camera_words.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "app/words.h"

namespace app {

core::Result<CameraPlace> read_camera(const world::TrackScene &scene, const std::string &word)
{
    if (word.empty() || same_word(word, "start")) return ViewerWorld::start_camera(scene);
    for (const world::CameraHint &c : scene.cameras)
        if (same_word(word, c.name)) return place_of(c.camera);
    const auto parts = split(word, ", ;");
    float n[6] = {};
    if (parts.size() > 6) return core::Error{"camera " + word + ": six numbers at most"};
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto value = number_of(parts[i]);
        if (!value) return core::Error{std::format("camera {}: the track has none of that name (it has {})", word, scene.cameras.size())};
        n[i] = static_cast<float>(*value);
    }
    if (parts.size() == 1) {
        if (n[0] < 0 || n[0] >= static_cast<float>(scene.cameras.size())) return core::Error{std::format("camera {}: the track has {}, counted from 0", word, scene.cameras.size())};
        return place_of(scene.cameras[static_cast<std::size_t>(n[0])].camera);
    }
    if (parts.size() < 5) return core::Error{"camera " + word + ": x,y,z,heading,pitch are needed"};
    return CameraPlace{{n[0], n[1], n[2]}, n[3] * core::kDegree, std::fmax(-1.55f, std::fmin(1.55f, n[4] * core::kDegree)), n[5] * core::kDegree};
}

bool is_camera_by_car(const std::string &word) { return same_word(word.substr(0, 4), "car,"); }

core::Result<CameraPlace> read_camera_by_car(const std::vector<PlacedCar> &cars, const std::string &word)
{
    const auto parts = split(word.substr(std::min<std::size_t>(word.size(), 4)), ", ;");
    float n[4] = {0, 7, 1.6f, 145};
    if (parts.size() > 4) return core::Error{"camera " + word + ": car,N,AWAY,HEIGHT,TURN at most"};
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto value = number_of(parts[i]);
        if (!value) return core::Error{"camera " + word + ": " + parts[i] + " is no number"};
        n[i] = static_cast<float>(*value);
    }
    if (n[0] < 0 || n[0] >= static_cast<float>(cars.size())) return core::Error{std::format("camera {}: there are {} cars, counted from 0", word, cars.size())};
    const PlacedCar &car = cars[static_cast<std::size_t>(n[0])];
    const core::Affine &body = car.placing.current.body;
    const core::Vec3 middle = body.point({car.car->shape.bounds.center().x, 0, 0.55f});
    const float turn = std::atan2(body.x.y, body.x.x) + n[3] * core::kDegree, away = std::max(n[1], 0.5f);
    const core::Vec3 from = middle + core::Vec3{std::cos(turn) * away, std::sin(turn) * away, n[2] - 0.55f};
    const core::Vec3 to = core::normalize(middle - from);
    return CameraPlace{from, std::atan2(to.y, to.x), std::asin(std::clamp(to.z, -0.999f, 0.999f)), 0};
}

std::string write_camera(const CameraPlace &p)
{
    std::string out = std::format("{:.2f},{:.2f},{:.2f},{:.1f},{:.1f}", p.position.x, p.position.y, p.position.z, std::remainder(p.heading, 2 * core::kPi) / core::kDegree,
                                  p.pitch / core::kDegree);
    if (p.fov_y > 0) out += std::format(",{:.1f}", p.fov_y / core::kDegree);
    return out;
}

} // namespace app
