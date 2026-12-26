#include "app/pressed_plants.h"

#include <cmath>

namespace app {
namespace {

constexpr float kFalls = 0.35f, kLies = 20, kRises = 10;                // seconds
constexpr float kPressed = 0.75f;                       // of its height
constexpr float kFalling[] = {0, 0.6f, 1.2f, 0.9f, 1};  // how far down it is, by the time that has gone
constexpr float kRising[] = {0, 0.1f, -0.2f, 0.6f, 1};  // by the time that is left
constexpr float kNextCar = 0.5f;                        // seconds with nothing on it: what comes then has just come
constexpr float kJump = 0.1f;                           // seconds: more than any step

// The authors' five numbers, with an even way through them where they had corners. at: 0..1
float along(const float (&points)[5], float at)
{
    const float place = std::clamp(at, 0.0f, 1.0f) * 4;
    const int i = std::min(static_cast<int>(place), 3);
    const float t = place - static_cast<float>(i);
    const float a = points[std::max(i - 1, 0)], b = points[i], c = points[i + 1], d = points[std::min(i + 2, 4)];
    return b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}

} // namespace

bool car_on_plant(const core::Affine &car, float half_length, float half_width, core::Vec3 foot, float radius)
{
    constexpr float kUnder = 0.9f, kOver = 1.2f;        // metres: one that flies over it does not touch it
    const core::Vec3 way = foot - car.origin;
    if (std::abs(way.x) + std::abs(way.y) > 2 * (half_length + half_width + radius)) return false;
    const float up = core::dot(way, core::normalize(car.z));
    if (up < -kUnder || up > kOver) return false;
    const float ahead = std::max(std::abs(core::dot(way, core::normalize(car.x))) - half_length, 0.0f);
    const float aside = std::max(std::abs(core::dot(way, core::normalize(car.y))) - half_width, 0.0f);
    return ahead * ahead + aside * aside <= radius * radius;
}

void PressedPlants::stand_all(std::size_t count)
{
    touches_.assign(count, {});
    kept_.clear();
    now_ = 0, kept_at_ = -1;
}

void PressedPlants::go_to(float now)
{
    if (now < now_) {
        if (now_ > kept_at_) kept_ = touches_, kept_at_ = now_;         // a replay begins anew as often as he likes: the first time counts
        for (std::vector<Touch> &list : touches_) {
            while (!list.empty() && list.back().begin > now) list.pop_back();
            if (!list.empty()) list.back().end = std::min(list.back().end, now);
        }
    } else if (now > now_ + kJump && std::abs(now - kept_at_) < kJump) {                // a step may have gone by since
        touches_ = kept_;
    }
    now_ = now;
}

bool PressedPlants::touch(std::size_t plant)
{
    std::vector<Touch> &list = touches_[plant];
    const bool comes = list.empty() || now_ - list.back().end > kNextCar;
    if (comes) list.push_back({now_, now_});
    else list.back().end = now_;
    return comes;
}

float PressedPlants::height(std::size_t plant) const
{
    const std::vector<Touch> &list = touches_[plant];
    float down = 0;                                     // when a car comes it goes on from where it is, also half way up
    for (std::size_t i = 0; i < list.size(); ++i) {
        const float until = i + 1 < list.size() ? list[i + 1].begin : now_, risen = (until - list[i].end - kLies) / kRises;
        if (risen > 0) down = along(kRising, 1 - risen);
        else down += (1 - down) * along(kFalling, (until - list[i].begin) / kFalls);
    }
    return 1 - kPressed * down;
}

} // namespace app
