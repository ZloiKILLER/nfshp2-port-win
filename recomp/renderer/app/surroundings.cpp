#include "app/surroundings.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

constexpr float kLoudness = 0.84f;                      // of all of them, times the sample's own
constexpr audio::Reverb kEcho{audio::ReverbKind::studio_small, 0.85f, 0, 0};
constexpr float kEchoComes = 0.15f, kEchoGoes = 1;      // seconds
constexpr float kOverhead = 1e5f, kFarBelow = 1000;     // metres
constexpr float kStorey = 2;                            // metres: ground nearer than that is the same ground

core::Vec2 seen_from_above(core::Vec3 v) { return {v.x, v.y}; }

// Radians from `forward` to the source, growing to the left.
float direction_to(core::Vec2 source, core::Vec3 ear, core::Vec3 forward)
{
    const core::Vec2 to = source - seen_from_above(ear);
    return std::remainder(std::atan2(to.y, to.x) - std::atan2(forward.y, forward.x), 2 * core::kPi);
}

// Twice as loud as recorded at the source, so that it stays at its loudest for a while, then down to nothing at the rim.
float loudness_in_ball(float away, float radius)
{
    if (away >= radius) return 0;
    const float x = away / radius;
    return std::min(1.0f, 2 * (1 - std::sqrt(2 * x - x * x)));
}

} // namespace

Surroundings::Surroundings(audio::Mixer &mixer, audio::BankId bank, const world::Soundscape &scape, const GroundMap &ground)
    : mixer_(mixer), scape_(scape), ground_(ground), loops_(scape.loops.size()), shots_(scape.one_shots.size())
{
    for (std::size_t i = 0; i < loops_.size(); ++i) loops_[i].sample = mixer_.find_sample(bank, scape.loops[i].sample);
    for (std::size_t i = 0; i < shots_.size(); ++i) shots_[i].sample = mixer_.find_sample(bank, scape.one_shots[i].sample);
}

Surroundings::~Surroundings()
{
    for (const Loop &l : loops_) mixer_.stop(l.voice, 0.3f);
    if (echoes_) mixer_.set_reverb({}, 0.3f);
}

void Surroundings::step(core::Vec3 ear, core::Vec3 forward, double seconds)
{
    for (std::size_t i = 0; i < loops_.size(); ++i) step_loop(scape_.loops[i], loops_[i], ear, forward);
    for (std::size_t i = 0; i < shots_.size(); ++i) step_shot(scape_.one_shots[i], shots_[i], ear, seconds);
    step_echo(ear);
}

void Surroundings::step_loop(const world::LoopingAmbient &what, Loop &loop, core::Vec3 ear, core::Vec3 forward)
{
    if (!loop.sample.valid()) return;
    const float away = core::length(what.source - seen_from_above(ear));
    const bool inside = what.in_ball ? away < what.ball_radius : what.area.holds(seen_from_above(ear));
    const float loudness = what.in_ball ? loudness_in_ball(away, what.ball_radius) : kLoudness;
    if (inside && (!loop.inside || !mixer_.is_playing(loop.voice))) {
        mixer_.stop(loop.voice);                        // one that still fades out
        audio::PlayRequest request;
        request.sample = loop.sample;
        request.volume = loudness;
        request.fade_in_seconds = what.in_ball ? 0 : what.fade_in;
        request.group = audio::SoundGroup::ambient;
        loop.voice = mixer_.play(request);
    }
    if (!inside && loop.inside) mixer_.stop(loop.voice, what.in_ball ? 0 : what.fade_out);
    if (inside && what.in_ball) mixer_.set_volume(loop.voice, loudness, 0.05f);
    if (inside && what.has_source && away > 0.01f) mixer_.set_direction(loop.voice, direction_to(what.source, ear, forward));
    loop.inside = inside;
}

void Surroundings::step_shot(const world::OneShotAmbient &what, Shot &shot, core::Vec3 ear, double seconds)
{
    if (!shot.sample.valid()) return;
    const bool inside = what.area.holds(seen_from_above(ear)), entered = inside && !shot.inside;
    shot.inside = inside;
    if (!inside) return;
    shot.left -= seconds;
    if (entered || (what.period > 0 && shot.left < 0)) call(what, shot);
}

void Surroundings::call(const world::OneShotAmbient &what, Shot &shot)
{
    using From = world::OneShotAmbient::From;
    auto spread = [this](float middle, float width) { return middle + (dice() - 0.5f) * width; };
    audio::PlayRequest request;
    request.sample = shot.sample;
    request.volume = kLoudness;
    request.pitch = std::exp2(spread(what.octaves, what.octaves_spread));
    request.group = audio::SoundGroup::ambient;
    request.direction = what.from == From::ahead ? 0 : what.from == From::any_side ? dice() * 2 * core::kPi : core::kPi / 2;
    mixer_.play(request);
    if (what.from == From::both_sides) {
        request.direction = -core::kPi / 2;
        mixer_.play(request);
    }
    shot.left = static_cast<double>(spread(what.period, what.period_spread));
}

// In a tunnel's area it echoes, but not on the hill above the tunnel: there the ground has other ground under it and none over it.
void Surroundings::step_echo(core::Vec3 ear)
{
    const bool in_area = std::any_of(scape_.reverbs.begin(), scape_.reverbs.end(), [&](const world::ReverbArea &r) { return r.area.holds(seen_from_above(ear)); });
    bool echoes = false;
    if (in_area) {
        if (const auto here = ground_.under(ear)) {
            const core::Vec3 floor = here->point;
            const auto over = ground_.under(floor, kOverhead);
            const auto below = ground_.under(floor - core::Vec3{0, 0, kStorey}, 0, kFarBelow);
            echoes = (over && over->point.z > floor.z + kStorey) || !below;
        }
    }
    if (echoes == echoes_) return;
    echoes_ = echoes;
    mixer_.set_reverb(echoes ? kEcho : audio::Reverb{}, echoes ? kEchoComes : kEchoGoes);
}

float Surroundings::dice()
{
    seed_ ^= seed_ << 13;
    seed_ ^= seed_ >> 17;
    seed_ ^= seed_ << 5;
    return static_cast<float>(seed_ >> 8) / 16777216.0f;
}

} // namespace app
