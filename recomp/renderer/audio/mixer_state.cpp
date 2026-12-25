#include "audio/mixer_state.h"

#include <algorithm>
#include <cmath>

namespace audio {
namespace {
constexpr float kCutSeconds = 0.003f;                   // a sound cut off is gone after this
}

Mixer::State::State(const MixerSetup &wanted) : setup(wanted), room(wanted.rate)
{
    for (Glide &volume : group_volume) volume.set(1, 0);
}

void Mixer::State::clean(Hold &hold)
{
    std::vector<VoiceId> ended;
    voices.each([&](VoiceId id, const Voice &v) {
        if (v.over) ended.push_back(id);
    });
    for (const VoiceId id : ended) {
        hold.thrown_away.push_back(std::move(voices.find(id)->bank));
        voices.remove(id);
    }
    std::vector<StreamId> done;
    streams.each([&](StreamId id, const Stream &s) {
        if (s.over) done.push_back(id);
    });
    for (const StreamId id : done) {
        Stream &s = *streams.find(id);
        s.feed->give_up();
        hold.thrown_away.push_back(std::move(s.feed));
        streams.remove(id);
    }
}

int Mixer::State::frames(float seconds) const
{
    return static_cast<int>(std::lround(std::clamp(static_cast<double>(seconds), 0.0, 3600.0) * setup.rate));
}

void Mixer::State::aim(Player &p, float pan, bool behind, int over_frames)
{
    const Sides middle = sides_for_pan(0), sides = speakers == SpeakerMode::mono ? middle : sides_for_pan(pan);
    if (speakers != SpeakerMode::surround) {
        p.sign = {1, 1};
        p.behind = false;
    } else if (behind != p.behind) {                    // the quieter side turns over, so that it is not heard to
        float &quieter = p.sign[sides.left < sides.right ? 0 : 1];
        quieter = -quieter;
        p.behind = behind;
    }
    Faders::Matrix m = {};
    if (p.channels == 1) m[0] = {sides.left * p.sign[0], sides.right * p.sign[1]};
    else if (speakers == SpeakerMode::mono) m[0] = m[1] = {middle.left, middle.right};
    else {                                              // a stereo sound keeps its sides; a pan turns one of them down
        m[0][0] = std::min(sides.left / middle.left, 1.0f) * p.sign[0];
        m[1][1] = std::min(sides.right / middle.right, 1.0f) * p.sign[1];
    }
    p.faders.send(m, over_frames);
}

void Mixer::State::aim_voice(Voice &v, int over_frames)
{
    if (v.aim == Voice::Aim::pan) {
        aim(v, v.pan, false, over_frames);
        return;
    }
    Placed heard{1, v.angle, 1};
    if (v.aim == Voice::Aim::place) {
        heard = hear_place(v.place, listeners);
        v.faders.distance.set(heard.volume, over_frames);
        v.moving_pitch = heard.pitch;
        set_step(v);
    }
    const Bearing bearing = bearing_for_angle(heard.angle);
    aim(v, bearing.pan, bearing.behind, over_frames);
}

void Mixer::State::move_over(const Player &p, Glide &knob, float to, float over_seconds) const
{
    knob.set(to, !p.begun ? 0 : frames(over_seconds > 0 ? over_seconds : kSettleSeconds));
}

void Mixer::State::set_step(Player &p) const { p.step = place_step(p.rate * p.pitch * p.moving_pitch / setup.rate); }

void Mixer::State::cut_off(Player &p) const
{
    p.stopping = p.leaving = true;
    if (!p.begun || p.waiting || p.frozen()) p.over = true;
    else p.faders.fade.set(0, frames(kCutSeconds));
}

void Mixer::State::fade_out(Player &p, float seconds) const
{
    p.stopping = true;
    if (!p.begun || p.waiting || p.frozen()) p.over = true;
    else p.faders.fade.set(0, std::max(frames(seconds), 1));
}

bool Mixer::State::make_room(int importance)
{
    int sounding = 0;
    Voice *least = nullptr;
    float least_loud = 0;
    voices.each([&](VoiceId, Voice &v) {
        if (v.gone()) return;
        ++sounding;
        const float loud = v.faders.volume.target() * v.faders.distance.target() * (v.begun ? v.envelope.level() * v.faders.fade.now() : 1.0f);
        if (least && (v.importance > least->importance || (v.importance == least->importance && loud >= least_loud))) return;
        least = &v;
        least_loud = loud;
    });
    if (sounding < setup.voices) return true;
    if (!least || least->importance > importance) return false;
    cut_off(*least);
    return true;
}

} // namespace audio
