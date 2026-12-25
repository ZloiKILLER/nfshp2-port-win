// The calls that play streams: music, speech, the sound of movies.
#include <algorithm>

#include "audio/mixer_state.h"

namespace audio {
namespace {

template <class Streams>
auto *alive(Streams &streams, StreamId id)
{
    auto *s = streams.find(id);
    return s && !s->gone() ? s : nullptr;
}

} // namespace

StreamId Mixer::play(StreamRequest request)
{
    if (!request.source) return {};
    Stream s;
    s.feed = std::make_shared<StreamFeed>(std::move(request.source), request.loops);
    s.channels = s.feed->channels();
    s.rate = s.feed->rate();
    s.group = request.group;
    s.pan = request.pan;
    s.paused = request.paused;
    s.faders.volume.set(request.volume, 0);
    s.faders.wet.set(request.reverb, 0);
    if (request.fade_in_seconds > 0) {
        s.faders.fade.set(0, 0);
        s.faders.fade.set(1, state_->frames(request.fade_in_seconds));
    }
    state_->reader.add(s.feed);

    State::Hold hold(*state_);
    state_->clean(hold);
    state_->set_step(s);
    state_->aim(s, s.pan, false, 0);
    return state_->streams.insert(std::move(s));
}

StreamId Mixer::queue_after(StreamId stream, std::unique_ptr<world::SoundStream> source)
{
    StreamRequest request;
    request.source = std::move(source);
    request.paused = true;                              // until it is known whom it follows
    {
        std::lock_guard hold(state_->lock);
        if (const Stream *before = alive(state_->streams, stream)) {
            request.volume = before->faders.volume.target();
            request.pan = before->pan;
            request.reverb = before->faders.wet.target();
            request.group = before->group;
        }
    }
    const StreamId id = play(std::move(request));
    std::lock_guard hold(state_->lock);
    if (Stream *s = alive(state_->streams, id)) {
        s->after = stream;
        s->waiting = alive(state_->streams, stream) != nullptr;
        s->paused = false;
    }
    return id;
}

void Mixer::stop(StreamId stream, float fade_seconds)
{
    std::lock_guard hold(state_->lock);
    Stream *s = alive(state_->streams, stream);
    if (!s) return;
    if (fade_seconds > 0) state_->fade_out(*s, fade_seconds);
    else state_->cut_off(*s);
}

void Mixer::pause(StreamId stream)
{
    std::lock_guard hold(state_->lock);
    if (Stream *s = alive(state_->streams, stream)) s->paused = true;
}

void Mixer::resume(StreamId stream)
{
    std::lock_guard hold(state_->lock);
    if (Stream *s = alive(state_->streams, stream)) s->paused = false;
}

bool Mixer::is_playing(StreamId stream) const
{
    std::lock_guard hold(state_->lock);
    return alive(state_->streams, stream) != nullptr;
}

void Mixer::set_volume(StreamId stream, float volume, float over_seconds)
{
    std::lock_guard hold(state_->lock);
    if (Stream *s = alive(state_->streams, stream)) state_->move_over(*s, s->faders.volume, volume, over_seconds);
}

void Mixer::set_pan(StreamId stream, float pan)
{
    std::lock_guard hold(state_->lock);
    Stream *s = alive(state_->streams, stream);
    if (!s) return;
    s->pan = pan;
    state_->aim(*s, pan, false, s->begun ? state_->frames(kSettleSeconds) : 0);
}

double Mixer::position_seconds(StreamId stream) const
{
    std::lock_guard hold(state_->lock);
    const Stream *s = alive(state_->streams, stream);
    return s ? static_cast<double>(s->heard) / s->rate : 0.0;
}

} // namespace audio
