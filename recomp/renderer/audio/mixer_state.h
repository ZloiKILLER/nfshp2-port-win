// What the mixer keeps. One lock guards all of it; the mix holds it for one block of 64 frames at a time.
#pragma once
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

#include "audio/envelope.h"
#include "audio/faders.h"
#include "audio/mixer.h"
#include "audio/resampler.h"
#include "audio/room.h"
#include "audio/sides.h"
#include "audio/stream_feed.h"

namespace audio {

struct Bank {
    world::SoundBank sounds;
    std::vector<float> pitch;                           // of each sample, over its rate
};

// What voices and streams have in common.
struct Player {
    Faders faders;
    SoundGroup group = SoundGroup::effects;
    std::size_t channels = 1;
    float pitch = 1, moving_pitch = 1;                  // asked for; from the Doppler effect
    double rate = 0;                                    // of the source, Hz
    SamplePlace step = 0;
    std::uint32_t part = 0;                             // of the way to the next sample
    float pan = 0;                                      // asked for
    std::array<float, 2> sign = {1, 1};                 // surround: one side turned over for what is behind
    bool behind = false;

    bool begun = false;                                 // it has sounded
    bool paused = false;
    bool waiting = false;                               // for the one it follows
    bool stopping = false;                              // over when its fade is
    bool leaving = false;                               // for the game it has ended: the last milliseconds of a sound cut off
    bool over = false;                                  // the game's thread takes it out

    // while a block is mixed
    std::size_t begins = 0;                             // at this frame of it
    bool mixed = false;

    bool gone() const { return over || leaving; }
    bool frozen() const { return faders.gate.now() == 0 && faders.gate.target() == 0; }
};

struct Voice : Player {
    std::shared_ptr<const Bank> bank;                   // keeps the samples
    const world::Sample *sample = nullptr;
    EnvelopeRun envelope;
    float own_volume = 1;                               // the sample's
    enum class Aim { pan, angle, place } aim = Aim::pan;
    float angle = 0;
    SoundPlace place;
    int importance = 0;
    VoiceId after;

    std::uint32_t at = 0;                               // the sample it is at
    bool loops = false, round_again = false;            // it has jumped back at least once
    std::uint64_t samples_left = std::numeric_limits<std::uint64_t>::max();
};

struct Stream : Player {
    std::shared_ptr<StreamFeed> feed;
    StreamId after;
    std::array<float, 2> before = {};                   // the last sample taken
    std::uint64_t heard = 0;                            // samples
    bool starving = false;
};

struct Mixer::State {
    explicit State(const MixerSetup &setup);

    // The lock, and what was thrown away under it: memory and files are given back only after it is open again.
    struct Hold {
        explicit Hold(State &state) : guard(state.lock) {}
        std::vector<std::shared_ptr<const void>> thrown_away;
        std::lock_guard<std::mutex> guard;
    };
    void clean(Hold &hold);                             // takes out what is over

    int frames(float seconds) const;
    void aim(Player &p, float pan, bool behind, int over_frames);
    void aim_voice(Voice &v, int over_frames);
    void move_over(const Player &p, Glide &knob, float to, float over_seconds) const;
    void set_step(Player &p) const;
    void cut_off(Player &p) const;                      // ends it at once, without a click
    void fade_out(Player &p, float seconds) const;
    bool make_room(int importance);                     // for one more voice

    void render(std::span<float> stereo);

    mutable std::mutex lock;
    MixerSetup setup;
    core::SlotMap<std::shared_ptr<Bank>, struct BankTag> banks;
    core::SlotMap<Voice, struct VoiceTag> voices;
    core::SlotMap<Stream, struct StreamTag> streams;
    std::vector<Listener> listeners{1};
    SpeakerMode speakers = SpeakerMode::stereo;
    std::array<Glide, kSoundGroupCount> group_volume;
    std::array<bool, kSoundGroupCount> group_paused = {};
    Glide master{1};
    Room room;
    float limit = 1, peak = 0, block_peak = 0;
    int starved = 0;
    StreamReader reader;                                // last: its thread ends first

private:
    struct Block;
    void mix(std::span<float> stereo);
    template <class T, class Tag>
    void mix_all(core::SlotMap<T, Tag> &players, Block &block);
    bool ready_to_sound(Player &p) const;
    std::size_t mix_one(Voice &v, Block &block);        // the frame it ended at
    std::size_t mix_one(Stream &s, Block &block);
    void add(Player &p, Block &block, std::size_t frames, const float *levels);
};

} // namespace audio
