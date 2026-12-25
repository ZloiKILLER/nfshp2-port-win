// The mixer as the game sees it: its banks and the knobs of the whole mix. Voices, streams and the mixing have files of their own.
#include "audio/mixer.h"

#include <algorithm>

#include "audio/mixer_state.h"
#include "core/log.h"

namespace audio {
namespace {

bool same_letters(std::string_view a, std::string_view b)
{
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return lower(x) == lower(y); });
}

// The mixing trusts these.
void make_sound(world::Sample &s, std::string_view bank)
{
    if (!s.right.empty() && s.right.size() != s.left.size()) {
        core::log_warning("{}/{}: its sides differ in length, only the left one plays", bank, s.name);
        s.right.clear();
    }
    if (s.loops && (s.loop_start >= s.loop_end || s.loop_end > s.left.size())) {
        core::log_warning("{}/{}: its loop is not inside it, it plays once", bank, s.name);
        s.loops = false;
    }
}

} // namespace

core::Result<std::unique_ptr<Mixer>> Mixer::create(const MixerSetup &setup)
{
    if (setup.rate < 8000 || setup.rate > 192000 || setup.voices < 1) return core::Error{"a mixer needs a rate of 8000 to 192000 Hz and voices"};
    return std::unique_ptr<Mixer>(new Mixer(std::make_unique<State>(setup)));
}

Mixer::Mixer(std::unique_ptr<State> state) : state_(std::move(state)) {}
Mixer::~Mixer() = default;
int Mixer::rate() const { return state_->setup.rate; }

BankId Mixer::add_bank(world::SoundBank sounds)
{
    auto bank = std::make_shared<Bank>();
    for (world::Sample &s : sounds.samples) make_sound(s, sounds.name);
    bank->pitch.assign(sounds.samples.size(), 1.0f);
    bank->sounds = std::move(sounds);
    const BankId old = find_bank(bank->sounds.name);

    State::Hold hold(*state_);
    state_->clean(hold);
    if (std::shared_ptr<Bank> *found = state_->banks.find(old)) {
        hold.thrown_away.push_back(std::move(*found));  // what plays from it holds it still
        state_->banks.remove(old);
    }
    return state_->banks.insert(std::move(bank));
}

void Mixer::remove_bank(BankId id)
{
    State::Hold hold(*state_);
    std::shared_ptr<Bank> *found = state_->banks.find(id);
    if (!found) return;
    state_->voices.each([&](VoiceId, Voice &v) {
        if (v.bank == *found && !v.gone()) state_->cut_off(v);
    });
    hold.thrown_away.push_back(std::move(*found));
    state_->banks.remove(id);
    state_->clean(hold);
}

BankId Mixer::find_bank(std::string_view name) const
{
    std::lock_guard hold(state_->lock);
    BankId found;
    state_->banks.each([&](BankId id, const std::shared_ptr<Bank> &b) {
        if (same_letters(b->sounds.name, name)) found = id;
    });
    return found;
}

const world::SoundBank *Mixer::bank(BankId id) const
{
    std::lock_guard hold(state_->lock);
    const std::shared_ptr<Bank> *found = state_->banks.find(id);
    return found ? &(*found)->sounds : nullptr;
}

SampleId Mixer::find_sample(BankId id, std::string_view name) const
{
    const world::SoundBank *b = bank(id);
    if (!b) return {};
    for (std::size_t i = 0; i < b->samples.size(); ++i)
        if (same_letters(b->samples[i].name, name)) return {id, static_cast<std::uint32_t>(i)};
    return {};
}

SampleId Mixer::find_sample(std::string_view bank, std::string_view name) const { return find_sample(find_bank(bank), name); }

bool Mixer::set_envelope(SampleId sample, const world::Envelope &envelope)
{
    std::lock_guard hold(state_->lock);
    std::shared_ptr<Bank> *b = state_->banks.find(sample.bank);
    if (!b || sample.index >= (*b)->sounds.samples.size()) return false;
    (*b)->sounds.samples[sample.index].envelope = envelope;
    return true;
}

bool Mixer::set_defaults(SampleId sample, float volume, float pan, float pitch, float reverb)
{
    std::lock_guard hold(state_->lock);
    std::shared_ptr<Bank> *b = state_->banks.find(sample.bank);
    if (!b || sample.index >= (*b)->sounds.samples.size()) return false;
    world::Sample &s = (*b)->sounds.samples[sample.index];
    s.volume = volume;
    s.pan = pan;
    s.reverb = reverb;
    (*b)->pitch[sample.index] = pitch;
    return true;
}

void Mixer::set_listeners(std::span<const Listener> listeners)
{
    State::Hold hold(*state_);
    state_->listeners.assign(listeners.begin(), listeners.end());
    state_->clean(hold);                                // called every frame, so nothing ended stays long
}

void Mixer::set_reverb(const Reverb &reverb, float over_seconds)
{
    std::lock_guard hold(state_->lock);
    state_->room.set(reverb, state_->frames(over_seconds > 0 ? over_seconds : kSettleSeconds));
}

void Mixer::set_group_volume(SoundGroup group, float volume, float over_seconds)
{
    std::lock_guard hold(state_->lock);
    state_->group_volume[static_cast<std::size_t>(group)].set(volume, state_->frames(over_seconds > 0 ? over_seconds : kSettleSeconds));
}

void Mixer::set_master_volume(float volume, float over_seconds)
{
    std::lock_guard hold(state_->lock);
    state_->master.set(volume, state_->frames(over_seconds > 0 ? over_seconds : kSettleSeconds));
}

void Mixer::set_speakers(SpeakerMode mode)
{
    std::lock_guard hold(state_->lock);
    if (state_->speakers == mode) return;
    state_->speakers = mode;
    const int over = state_->frames(kSettleSeconds);
    state_->voices.each([&](VoiceId, Voice &v) { state_->aim_voice(v, over); });
    state_->streams.each([&](StreamId, Stream &s) { state_->aim(s, s.pan, false, over); });
}

void Mixer::pause_group(SoundGroup group, bool paused)
{
    std::lock_guard hold(state_->lock);
    state_->group_paused[static_cast<std::size_t>(group)] = paused;
}

void Mixer::stop_all()
{
    State::Hold hold(*state_);
    state_->voices.each([&](VoiceId, Voice &v) {
        if (!v.gone()) state_->cut_off(v);
    });
    state_->streams.each([&](StreamId, Stream &s) {
        if (!s.gone()) state_->cut_off(s);
    });
    state_->clean(hold);
}

MixerState Mixer::state() const
{
    State::Hold hold(*state_);
    state_->clean(hold);
    MixerState now;
    state_->voices.each([&](VoiceId, const Voice &v) { now.voices += !v.gone(); });
    state_->streams.each([&](StreamId, const Stream &s) { now.streams += !s.gone(); });
    now.streams_starved = state_->starved;
    now.peak = state_->peak;
    return now;
}

void Mixer::render(std::span<float> stereo) { state_->render(stereo); }

} // namespace audio
