#include "app/last_places.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

constexpr float kSameThing = 3;                         // metres in a step, for what is known by its place alone

float away(const core::Affine &a, const core::Affine &b)
{
    return core::length(a.origin - b.origin) + core::length(a.x - b.x) + core::length(a.y - b.y) + core::length(a.z - b.z);
}

} // namespace

Before place_before(const core::Affine &last, std::uint32_t ago, const core::Affine &now)
{
    if (ago == 0 || ago > kRemembered) return {now, true};
    const core::Affine then = ago == 1 ? last : core::between(last, now, static_cast<float>(ago - 1) / static_cast<float>(ago));
    if (core::length(now.origin - then.origin) > kLeap) return {now, true};
    return {then, false};
}

bool goes_on(const Eye &before, const Eye &now)
{
    const world::Camera &a = before.at, &b = now.at;
    if (before.camera != now.camera || before.seat != now.seat) return false;
    if ((before.mover != now.mover || now.new_mover) && !before.takes_over && !now.takes_over) return false;
    return core::length(a.position - b.position) <= 9 && core::dot(a.forward, b.forward) >= 0.8f && std::abs(a.fov_y - b.fov_y) <= 0.2f;
}

const CarPlaces::Place &CarPlaces::drawn(std::uint32_t car, const core::Affine &now, std::uint32_t step)
{
    std::vector<Place> &places = cars_[car];
    std::erase_if(places, [step](const Place &p) { return step - p.step > kRemembered; });
    Place *nearest = nullptr;
    for (Place &p : places) {
        const float d = away(p.current, now);
        if (p.step == step) {
            if (d < 1e-3f) return p;
            continue;
        }
        if (core::length(p.current.origin - now.origin) > kLeap * static_cast<float>(step - p.step)) continue;
        if (!nearest || d < away(nearest->current, now)) nearest = &p;
    }
    if (nearest) {
        const Before before = place_before(nearest->current, step - nearest->step, now);
        nearest->previous = before.place, nearest->current = now, nearest->jumped = before.jumped, nearest->step = step;
        return *nearest;
    }
    int slot = 0;
    while (std::any_of(places.begin(), places.end(), [slot](const Place &p) { return p.slot == slot; })) ++slot;
    return places.emplace_back(Place{slot, now, now, true, step});
}

bool CarPlaces::at_several(std::uint32_t car, std::uint32_t step) const
{
    const auto known = cars_.find(car);
    return known != cars_.end() && std::count_if(known->second.begin(), known->second.end(), [step](const Place &p) { return step - p.step <= 1; }) > 1;
}

void CarPlaces::forget_old(std::uint32_t step)
{
    std::erase_if(cars_, [step](const auto &car) { return std::all_of(car.second.begin(), car.second.end(), [step](const Place &p) { return step - p.step > kRemembered; }); });
}

KindPlaces::Place *KindPlaces::find(std::uint32_t body, core::Vec3 local, std::uint32_t step)
{
    Place *own = nullptr, *other = nullptr;
    float to_own = 0, to_other = kSameThing;
    int of_body = 0;
    for (Place &p : places_) {
        if (step - p.step > kRemembered) continue;
        of_body += p.body == body;
        if (p.step == step) continue;
        const float d = core::length(p.local.origin - local);
        if (p.body == body) {
            if (d <= kLeap * static_cast<float>(step - p.step) && (!own || d < to_own)) own = &p, to_own = d;
        } else if (!p.steady && d < to_other) {
            other = &p, to_other = d;
        }
    }
    if (own && (of_body == 1 || to_own < kSameThing)) {
        own->steady = true;
        return own;
    }
    if (other) other->body = body;
    return other;
}

void KindPlaces::add(const Place &place)
{
    (void)empty_at(place.step);
    places_.push_back(place);
}

bool KindPlaces::empty_at(std::uint32_t step)
{
    std::erase_if(places_, [step](const Place &p) { return step - p.step > kRemembered; });
    return places_.empty();
}

void StripPlaces::begin_step()
{
    std::swap(last_, now_);
    now_.clear();
}

std::vector<core::Vec3> StripPlaces::before(std::uint64_t kind, std::span<const core::Vec3> now)
{
    const std::vector<core::Vec3> own(now.begin(), now.end());
    std::vector<std::vector<core::Vec3>> &strips = now_[kind];
    const std::size_t n = strips.size();
    strips.push_back(own);
    const auto known = last_.find(kind);
    if (known == last_.end() || n >= known->second.size() || known->second[n].size() != own.size()) return own;
    const std::vector<core::Vec3> &last = known->second[n];
    for (std::size_t i = 0; i < own.size(); ++i)
        if (core::length(own[i] - last[i]) > kLeap) return own;
    return last;
}

} // namespace app
