#include "app/viewer_world.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace app {
namespace {

constexpr std::uint64_t kFirstCarId = 1000;             // times kCarPartIds
constexpr std::uint64_t kShownCarId = 999;
constexpr float kLane = 1.8f;                           // metres from the way's middle: the two that drive keep to different sides
constexpr float kGridBeside = 25;                       // a grid farther off lies on another road

core::Vec3 along(float heading) { return {std::cos(heading), std::sin(heading), 0}; }
float heading_of(const core::Affine &a) { return std::atan2(a.x.y, a.x.x); }

// How far from the way's middle, to that side, the ground is even at all the places of the grid, less half a car; metres.
float even_ground(const StagedTrack &track, const std::vector<RoadLoop::Spot> &places, float side)
{
    constexpr float kEach = 0.5f, kFarthest = 9, kKerb = 0.2f, kHalfCar = 1.2f;
    float even = kFarthest;
    for (const RoadLoop::Spot &s : places) {
        const RoadLoop::Place p = track.road.at(s.at);
        const core::Vec3 out = core::Vec3{-std::sin(p.heading), std::cos(p.heading), 0} * side;
        float z = p.position.z;
        for (float b = 0; b <= even; b += kEach) {
            core::Vec3 at = p.position + out * b;
            at.z = z;
            const auto hit = track.ground.under(at, 1, 1);
            if (!hit || (b > 0 && std::abs(hit->point.z - z) > kKerb)) even = b - kEach;
            else z = hit->point.z;
        }
    }
    return std::max(kLane, even - kHalfCar);
}

} // namespace

ViewerWorld::ViewerWorld(std::vector<std::string> grid, std::vector<std::string> all) : grid_(std::move(grid)), all_(std::move(all)) {}

CameraPlace ViewerWorld::start_camera(const world::TrackScene &scene)
{
    if (!scene.start_grid.empty()) {                    // behind the grid's last cars, looking over them down the road
        const core::Affine &first = scene.start_grid.front().pose;
        const core::Affine &last = scene.start_grid.back().pose;
        const float heading = heading_of(first);
        return {last.origin - along(heading) * 9 + core::Vec3{-std::sin(heading), std::cos(heading), 0} * 1.5f + core::Vec3{0, 0, 2.4f}, heading, -7 * core::kDegree, 0};
    }
    if (!scene.cameras.empty()) return place_of(scene.cameras.front().camera);
    core::Aabb all;
    for (const world::Section &s : scene.sections)
        if (s.number < world::kFirstFarSection) all.join(s.bounds);
    const core::Vec3 middle = all.empty() ? core::Vec3{} : all.center();
    return {{middle.x, middle.y, all.empty() ? 50 : all.high.z + 50}, 0, -30 * core::kDegree, 0};
}

std::unique_ptr<StagedTrack> ViewerWorld::take_track(std::unique_ptr<StagedTrack> track)
{
    std::swap(track, track_);
    for (auto &d : driving_) d.reset();
    places_.clear();
    if (track_ && !track_->road.empty())
        for (const world::StartPlace &p : track_->scene.start_grid) places_.push_back(track_->road.nearest(p.pose.origin));
    if (std::any_of(places_.begin(), places_.end(), [](RoadLoop::Spot s) { return std::abs(s.beside) > kGridBeside; })) places_.clear();
    if (track_ && !track_->road.empty()) room_left_ = even_ground(*track_, places_, 1), room_right_ = even_ground(*track_, places_, -1);
    shown_pose_.reset();
    shown_name_.clear();
    riding_.reset();
    placed_ = false;
    seconds_ = previous_seconds_ = 0;
    if (track_) camera_.put(start_camera(track_->scene));
    return track;
}

void ViewerWorld::take_car(std::unique_ptr<StagedCar> car)
{
    const std::string name = car->model.name;
    std::unique_ptr<StagedCar> &place = loaded_[name];
    if (!place) place = std::move(car);                 // asked for once, so there is never a second
}

const StagedCar *ViewerWorld::find(const std::string &name) const
{
    const auto at = loaded_.find(name);
    return at == loaded_.end() ? nullptr : at->second.get();
}

std::vector<std::unique_ptr<StagedCar>> ViewerWorld::take_unused_cars()
{
    std::vector<std::unique_ptr<StagedCar>> out;
    for (auto at = loaded_.begin(); at != loaded_.end();) {
        const bool used = at->first == shown_name_ || std::find(grid_.begin(), grid_.end(), at->first) != grid_.end() ||
                          std::any_of(cars_.begin(), cars_.end(), [&](const PlacedCar &c) { return c.car == at->second.get(); });
        if (used) {
            ++at;
            continue;
        }
        std::erase(asked_, at->first);
        out.push_back(std::move(at->second));
        at = loaded_.erase(at);
    }
    return out;
}

std::vector<std::string> ViewerWorld::wanted_cars()
{
    std::vector<std::string> wanted;
    auto want = [&](const std::string &name) {
        if (name.empty() || loaded_.contains(name) || std::find(asked_.begin(), asked_.end(), name) != asked_.end()) return;
        asked_.push_back(name);
        wanted.push_back(name);
    };
    want(shown_name_);
    for (const std::string &name : grid_) want(name);
    return wanted;
}

// Its side of the road, but round the cars that stand on the grid there: metres to the left of the way's middle.
float ViewerWorld::lane_for(std::size_t which) const
{
    constexpr float kApart = 2.4f, kLooksAhead = 90, kLooksBack = 6;                       // to the other side takes some 60 m
    const bool first_is_left = places_.size() > 1 && places_[0].beside > places_[1].beside;
    const float lane = first_is_left == (which == 0) ? kLane : -kLane;
    const RoadLoop::Spot now = driving_[which]->driver.spot();
    std::vector<RoadLoop::Spot> others;                 // how far ahead, and where
    for (std::size_t i = 0; i < std::min(places_.size(), grid_.size()); ++i) {
        const float ahead = track_->road.between(now.at, places_[i].at);
        const bool stands = i >= driving_.size() || !driving_[i];
        if (stands && ahead > -kLooksBack && ahead < kLooksAhead) others.push_back({ahead, places_[i].beside});
    }
    if (others.empty()) return lane;
    if (which == 1 && driving_[0]) {                    // the second leaves the first its place
        const RoadLoop::Spot first = driving_[0]->driver.spot();
        const float ahead = track_->road.between(now.at, first.at);
        if (std::abs(ahead) < 8) others.push_back({ahead, first.beside});
    }
    float best = lane, least = 1e9f;
    for (float b = -room_right_; b <= room_left_; b += 0.1f) {
        float cost = std::abs(b - lane) * 0.005f;       // squares: between two that stand close it takes the middle
        for (const RoadLoop::Spot &o : others) {
            const float turns = std::max(1.0f, o.at * 0.09f);                              // so far aside it can be by then
            const float by_then = now.beside + std::clamp(b - now.beside, -turns, turns);
            const float lacks = std::max(0.0f, kApart - std::abs(by_then - o.beside));
            cost += lacks * lacks;
        }
        if (cost < least) best = b, least = cost;
    }
    return best;
}

void ViewerWorld::start_or_stop(std::size_t which)
{
    std::optional<Driving> &d = driving_[which];
    if (d) {
        d.reset();
        return;
    }
    if (track_->road.empty()) {
        hint_ = "no road was found on this track";
        return;
    }
    // From its place on the grid if the camera looks on from behind; else into the picture, a little ahead of the camera.
    const RoadLoop &road = track_->road;
    const float eye = road.nearest(camera_.current().position).at;
    if (which < places_.size()) {
        const float ahead = road.between(eye, places_[which].at);
        if (ahead > 0 && ahead < 120) d.emplace(RoadDriver(places_[which]));
    }
    if (!d) {
        const float at = eye + (which == 0 ? 30.0f : 18.0f);
        d.emplace(RoadDriver({at < road.length() || road.closed() ? at : 0, which == 0 ? -kLane : kLane}));
    }
}

void ViewerWorld::show_next_car(int by)
{
    if (all_.empty()) return;
    const auto now = std::find(all_.begin(), all_.end(), shown_name_);
    const auto count = static_cast<std::ptrdiff_t>(all_.size());
    const std::ptrdiff_t next = now == all_.end() ? (by > 0 ? 0 : count - 1) : ((now - all_.begin() + by) % count + count) % count;
    shown_name_ = all_[static_cast<std::size_t>(next)];
    if (shown_pose_) return;                            // it takes the place of the one before
    const CameraPlace &c = camera_.current();
    shown_pose_.emplace();
    shown_pose_->body.origin = c.position + along(c.heading) * 7;
    shown_pose_->body = core::translation(shown_pose_->body.origin) * core::rotation_z(c.heading + 140 * core::kDegree);        // its front quarter
}

// Before the camera's own step it may have to jump, after it the car carries it on.
void ViewerWorld::ride_along(bool asked)
{
    std::optional<std::size_t> first;
    for (std::size_t i = driving_.size(); i-- > 0;)
        if (driving_[i]) first = i;
    if (asked && !first) hint_ = "no car is driving: 1 or 2 starts one";
    const std::optional<std::size_t> before = riding_;
    if (asked) riding_ = riding_ ? std::nullopt : first;
    else if (riding_ && !driving_[*riding_]) riding_ = first;           // its car went back to the grid: with the other one, if there is one
    if (!riding_) return;
    const Driving &d = *driving_[*riding_];
    if (riding_ != before || d.driver.jumped()) ride_.begin(track_->road, track_->ground, d.spot_before, camera_);
}

void ViewerWorld::place_cars()
{
    cars_.clear();
    const auto add = [&](const StagedCar *car, std::uint64_t id, const CarPose &before, const CarPose &now, bool jumped, bool lights) {
        PlacedCar p;
        p.car = car;
        p.placing = {id * kCarPartIds, before, now, jumped, car->model.facts.default_skin + paints_[car->model.name], {lights, now.braking}};
        const int skins = std::max(1, static_cast<int>(car->model.skins.size()));
        p.placing.skin = (p.placing.skin % skins + skins) % skins;
        cars_.push_back(std::move(p));
    };
    const bool lights = weather_choice_ >= 2;           // the dark and the wet ones
    const std::vector<world::StartPlace> &places = track_->scene.start_grid;
    for (std::size_t i = 0; i < grid_.size(); ++i) {
        const StagedCar *car = find(grid_[i]);
        if (!car) continue;
        if (i < driving_.size() && driving_[i]) {
            const Driving &d = *driving_[i];
            add(car, kFirstCarId + i, d.before, d.driver.pose(), d.driver.jumped(), lights);
        } else if (i < places.size()) {
            CarPose stands;
            stands.body = stand_on(track_->ground, car->shape, places[i].pose.origin, heading_of(places[i].pose));
            add(car, kFirstCarId + i, stands, stands, !placed_, lights);
        }
    }
    if (const StagedCar *car = find(shown_name_); car && shown_pose_) {
        CarPose stands;
        stands.body = stand_on(track_->ground, car->shape, shown_pose_->body.origin, heading_of(shown_pose_->body));
        add(car, kShownCarId, stands, stands, !placed_, lights);
    }
}

void ViewerWorld::step(const Wishes &wishes, double seconds)
{
    previous_seconds_ = seconds_;
    seconds_ += seconds;
    if (!track_) return;
    if (wishes.track || wishes.car || wishes.drive_first || wishes.drive_second || wishes.ride_along || wishes.next_weather || wishes.next_paint) hint_.clear();
    if (wishes.next_weather) weather_choice_ = (weather_choice_ + 1) % weather_choices();
    if (wishes.car) show_next_car(wishes.car);
    if (wishes.next_paint) {                            // of the car looked at, else of the one nearest to the camera
        std::string name = shown_name_;
        float nearest = 1e9f;
        for (const PlacedCar &c : cars_)
            if (const float away = core::length(c.placing.current.body.origin - camera_.current().position); shown_name_.empty() && away < nearest) nearest = away, name = c.car->model.name;
        if (!name.empty()) ++paints_[name];
    }
    if (wishes.drive_first) start_or_stop(0);
    if (wishes.drive_second) start_or_stop(1);

    for (std::size_t i = 0; i < driving_.size(); ++i) {
        if (!driving_[i]) continue;
        Driving &d = *driving_[i];
        const StagedCar *car = i < grid_.size() ? find(grid_[i]) : nullptr;
        d.before = d.driver.pose();
        d.spot_before = d.driver.spot();
        d.driver.keep_to(lane_for(i));
        d.driver.step(track_->road, track_->plan, track_->ground, car ? car->shape : CarShape(), seconds);
        if (d.driver.jumped()) {
            d.before = d.driver.pose();
            d.spot_before = d.driver.spot();
        }
    }

    ride_along(wishes.ride_along);
    camera_.step(wishes, seconds);
    if (riding_) ride_.step(track_->road, track_->ground, driving_[*riding_]->spot_before, driving_[*riding_]->driver.spot(), camera_);
    weather_ = choose_weather(weather_at(track_->scene, camera_.current().position), weather_choice_);
    place_cars();
    placed_ = true;
}

} // namespace app
