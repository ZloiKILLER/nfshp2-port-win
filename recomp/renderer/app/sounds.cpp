#include "app/sounds.h"

#include <utility>

#include "core/log.h"

namespace app {

Sounds::Sounds(const SoundSettings &settings, const core::FileTree &data) : settings_(settings), data_(data), tunes_(disc::list_music(data)) {}

core::Result<std::unique_ptr<Sounds>> Sounds::create(const SoundSettings &settings, const core::FileTree &data, bool aloud)
{
    std::unique_ptr<Sounds> sounds(new Sounds(settings, data));
    const audio::MixerSetup setup;
    auto mixer = audio::Mixer::create(setup);
    if (!mixer) return core::Error{mixer.error()};
    sounds->mixer_ = std::move(*mixer);
    sounds->mixer_->set_master_volume(settings.volume);
    sounds->mixer_->set_group_volume(audio::SoundGroup::ambient, settings.surroundings);
    sounds->mixer_->set_group_volume(audio::SoundGroup::music, settings.music);
    if (aloud) {
        platform::AudioOutputSetup device;
        device.rate = setup.rate;
        device.fill = [m = sounds->mixer_.get()](std::span<float> stereo) { m->render(stereo); };
        auto output = platform::AudioOutput::open(std::move(device));
        if (!output) return core::Error{output.error()};
        sounds->output_ = std::move(*output);
    }
    return sounds;
}

void Sounds::set_track(const StagedTrack *track)
{
    surroundings_.reset();
    if (bank_.valid()) mixer_->remove_bank(std::exchange(bank_, {}));
    if (!track) return;
    bank_ = mixer_->add_bank(track->sounds);
    surroundings_ = std::make_unique<Surroundings>(*mixer_, bank_, track->scene.sounds, track->ground);
}

void Sounds::step(const ViewerWorld &world, double seconds)
{
    const world::Camera eye = camera_at(world.camera().current(), 1);
    const audio::Listener listener{eye.position, eye.forward, eye.up, {}};
    mixer_->set_listeners({&listener, 1});
    if (surroundings_) surroundings_->step(eye.position, eye.forward, seconds);
    if (music_on_ && !mixer_->is_playing(music_)) next_music();
}

void Sounds::silence(bool on) { mixer_->set_master_volume(on ? 0 : settings_.volume, 0.2f); }

bool Sounds::start(std::size_t tune)
{
    auto source = disc::open_music(data_, tunes_[tune].number);
    if (!source) {
        core::log_error("{}", source.error());
        return false;
    }
    mixer_->stop(music_, 0.3f);
    audio::StreamRequest request;
    request.source = std::move(*source);
    music_ = mixer_->play(std::move(request));
    return music_.valid();
}

std::string Sounds::next_music()
{
    for (std::size_t tried = 0; tried < tunes_.size(); ++tried) {
        const std::size_t tune = tune_++ % tunes_.size();
        if (!start(tune)) continue;
        music_on_ = true;
        return tunes_[tune].artist + " - " + tunes_[tune].title;
    }
    music_on_ = false;
    return "no music on the disc";
}

void Sounds::stop_music()
{
    music_on_ = false;
    mixer_->stop(music_, 0.5f);
}

} // namespace app
