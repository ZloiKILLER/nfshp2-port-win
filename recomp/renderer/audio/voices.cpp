// The calls that play samples of banks.
#include <algorithm>
#include <cmath>

#include "audio/mixer_state.h"

namespace audio {
namespace {

std::uint64_t whole_samples(double seconds, int rate) { return static_cast<std::uint64_t>(std::llround(std::clamp(seconds, 0.0, 86400.0) * rate)); }

template <class Voices>
auto *alive(Voices &voices, VoiceId id)
{
    auto *v = voices.find(id);
    return v && !v->gone() ? v : nullptr;
}

} // namespace

VoiceId Mixer::play(const PlayRequest &request)
{
    State::Hold hold(*state_);
    state_->clean(hold);
    const std::shared_ptr<Bank> *bank = state_->banks.find(request.sample.bank);
    if (!bank || request.sample.index >= (*bank)->sounds.samples.size()) return {};
    const world::Sample &s = (*bank)->sounds.samples[request.sample.index];
    if (s.rate <= 0 || s.left.empty()) return {};
    if (!state_->make_room(request.importance)) return {};

    Voice v;
    v.bank = *bank;
    v.sample = &s;
    v.channels = s.right.empty() ? 1 : 2;
    v.group = request.group;
    v.importance = request.importance;
    v.paused = request.paused;
    v.rate = static_cast<double>(s.rate) * (*bank)->pitch[request.sample.index];
    v.pitch = request.pitch;
    v.own_volume = s.volume;
    v.envelope.begin(request.envelope.value_or(s.envelope), state_->setup.rate);
    v.faders.volume.set(request.volume * v.own_volume, 0);
    v.faders.wet.set(request.reverb.value_or(s.reverb), 0);
    if (request.fade_in_seconds > 0) {
        v.faders.fade.set(0, 0);
        v.faders.fade.set(1, state_->frames(request.fade_in_seconds));
    }
    v.pan = request.pan.value_or(s.pan);
    if (request.place) {
        v.aim = Voice::Aim::place;
        v.place = *request.place;
    } else if (request.direction) {
        v.aim = Voice::Aim::angle;
        v.angle = *request.direction;
    }
    state_->set_step(v);
    state_->aim_voice(v, 0);

    v.loops = s.loops;
    std::uint64_t at = whole_samples(request.start_seconds, s.rate);
    if (v.loops && at >= s.loop_end) at = s.loop_start + (at - s.loop_end) % (s.loop_end - s.loop_start);
    v.at = static_cast<std::uint32_t>(std::min<std::uint64_t>(at, s.left.size()));
    if (request.length_seconds > 0) v.samples_left = std::max<std::uint64_t>(whole_samples(request.length_seconds, s.rate), 1);
    v.after = request.after;
    v.waiting = alive(state_->voices, request.after) != nullptr;
    return state_->voices.insert(std::move(v));
}

void Mixer::stop(VoiceId voice, float fade_seconds)
{
    std::lock_guard hold(state_->lock);
    Voice *v = alive(state_->voices, voice);
    if (!v) return;
    if (fade_seconds == 0) state_->cut_off(*v);
    else if (fade_seconds > 0) state_->fade_out(*v, fade_seconds);
    else if (!v->begun || v->waiting || v->frozen()) v->over = true;
    else {
        v->stopping = true;
        v->envelope.release();
    }
}

void Mixer::pause(VoiceId voice)
{
    std::lock_guard hold(state_->lock);
    if (Voice *v = alive(state_->voices, voice)) v->paused = true;
}

void Mixer::resume(VoiceId voice)
{
    std::lock_guard hold(state_->lock);
    if (Voice *v = alive(state_->voices, voice)) v->paused = false;
}

bool Mixer::is_playing(VoiceId voice) const
{
    std::lock_guard hold(state_->lock);
    return alive(state_->voices, voice) != nullptr;
}

bool Mixer::is_paused(VoiceId voice) const
{
    std::lock_guard hold(state_->lock);
    const Voice *v = alive(state_->voices, voice);
    return v && v->paused;
}

double Mixer::position_seconds(VoiceId voice) const
{
    std::lock_guard hold(state_->lock);
    const Voice *v = alive(state_->voices, voice);
    return v ? (v->at + static_cast<double>(v->part) / static_cast<double>(kOneSample)) / v->sample->rate : 0.0;
}

void Mixer::set_volume(VoiceId voice, float volume, float over_seconds)
{
    std::lock_guard hold(state_->lock);
    if (Voice *v = alive(state_->voices, voice)) state_->move_over(*v, v->faders.volume, volume * v->own_volume, over_seconds);
}

void Mixer::set_pan(VoiceId voice, float pan)
{
    std::lock_guard hold(state_->lock);
    Voice *v = alive(state_->voices, voice);
    if (!v) return;
    v->aim = Voice::Aim::pan;
    v->pan = pan;
    state_->aim_voice(*v, v->begun ? state_->frames(kSettleSeconds) : 0);
}

void Mixer::set_direction(VoiceId voice, float angle)
{
    std::lock_guard hold(state_->lock);
    Voice *v = alive(state_->voices, voice);
    if (!v) return;
    v->aim = Voice::Aim::angle;
    v->angle = angle;
    state_->aim_voice(*v, v->begun ? state_->frames(kSettleSeconds) : 0);
}

void Mixer::set_place(VoiceId voice, const SoundPlace &place)
{
    std::lock_guard hold(state_->lock);
    Voice *v = alive(state_->voices, voice);
    if (!v) return;
    v->aim = Voice::Aim::place;                         // the mix turns it into loudness, pan and pitch
    v->place = place;
}

void Mixer::set_pitch(VoiceId voice, float pitch)
{
    std::lock_guard hold(state_->lock);
    Voice *v = alive(state_->voices, voice);
    if (!v) return;
    v->pitch = pitch;
    state_->set_step(*v);
}

void Mixer::set_reverb_amount(VoiceId voice, float amount)
{
    std::lock_guard hold(state_->lock);
    if (Voice *v = alive(state_->voices, voice)) state_->move_over(*v, v->faders.wet, amount, 0);
}

void Mixer::set_envelope(VoiceId voice, const world::Envelope &envelope)
{
    std::lock_guard hold(state_->lock);
    if (Voice *v = alive(state_->voices, voice)) v->envelope.change(envelope);
}

void Mixer::leave_loop(VoiceId voice)
{
    std::lock_guard hold(state_->lock);
    if (Voice *v = alive(state_->voices, voice)) v->loops = false;
}

} // namespace audio
