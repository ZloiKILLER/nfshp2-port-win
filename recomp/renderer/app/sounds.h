// What is heard while the viewer runs: the surroundings of the track, and music when asked for.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "app/surroundings.h"
#include "app/viewer_world.h"
#include "audio/mixer.h"
#include "core/files.h"
#include "core/result.h"
#include "import/sounds.h"
#include "platform/audio_output.h"

namespace app {

struct SoundSettings {
    float volume = 1;                                   // 0..1, each of them
    float surroundings = 1;
    float music = 0.7f;
};

class Sounds {
public:
    // Without a device (`aloud` false) the mix goes nowhere: for tests.
    static core::Result<std::unique_ptr<Sounds>> create(const SoundSettings &settings, const core::FileTree &data, bool aloud = true);

    // Before the old track goes away: none, or the new one with the bank read with it.
    void set_track(const StagedTrack *track);
    void step(const ViewerWorld &world, double seconds);
    void silence(bool on);                              // while the window is not looked at

    // The next tune, or the first; its name. Plays on through the list by itself.
    std::string next_music();
    void stop_music();

    audio::Mixer &mixer() { return *mixer_; }

private:
    Sounds(const SoundSettings &settings, const core::FileTree &data);
    bool start(std::size_t tune);

    SoundSettings settings_;
    const core::FileTree &data_;
    std::unique_ptr<audio::Mixer> mixer_;
    std::unique_ptr<Surroundings> surroundings_;
    audio::BankId bank_;
    std::vector<disc::MusicInfo> tunes_;
    std::size_t tune_ = 0;
    bool music_on_ = false;
    audio::StreamId music_;
    std::unique_ptr<platform::AudioOutput> output_;     // last: it stops asking before the mixer goes
};

} // namespace app
