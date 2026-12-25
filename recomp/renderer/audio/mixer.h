// Plays samples of banks and streams together into a stereo signal. The game's sound code talks to this; the device is behind
// platform/audio_output.h, which calls render().
//
// Units: volumes 0..1, straight (0.5 is half the wave's height); pan -1 left .. 1 right; angles in radians, 0 ahead, growing to the
// left as headings do; times in seconds; pitch: how many times as fast as recorded.
// Threads: every call but render() from the game's thread; render() from the device's thread. render() never waits for a file or
// allocates memory.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "audio/reverb.h"
#include "core/handle.h"
#include "core/math.h"
#include "core/result.h"
#include "core/slot_map.h"
#include "world/sound.h"
#include "world/streams.h"

namespace audio {

using BankId = core::Key<struct BankTag>;
using VoiceId = core::Key<struct VoiceTag>;             // of a sound that plays, waits or is paused; stale once it has ended
using StreamId = core::Key<struct StreamTag>;

struct SampleId {
    BankId bank;
    std::uint32_t index = 0;            // in SoundBank::samples
    constexpr bool valid() const { return bank.valid(); }
    friend constexpr bool operator==(SampleId, SampleId) = default;
};

// Volume knobs the player has. A voice's group sets which one it follows.
enum class SoundGroup : std::uint8_t { effects, engine, ambient, speech, music, menu, movie };
inline constexpr int kSoundGroupCount = 7;

enum class SpeakerMode : std::uint8_t { mono, stereo, surround };       // surround: stereo a surround decoder can unfold

// Where a sound is in the world. It is turned into volume, pan and a Doppler pitch against the listeners in every mix block.
struct SoundPlace {
    core::Vec3 position;
    core::Vec3 velocity;                // metres a second
    float full_volume_within = 5;       // metres
    float silent_beyond = 200;          // metres; between the two it falls as 1 / distance
    float doppler = 0;                  // 0: none, 1: as in nature
};

struct PlayRequest {
    SampleId sample;
    float volume = 1;                   // times the sample's own
    std::optional<float> pan;           // none: the sample's own
    std::optional<float> direction;     // radians round the listener, instead of a pan
    std::optional<SoundPlace> place;    // in the world, instead of both
    float pitch = 1;                    // times the sample's own rate
    std::optional<float> reverb;        // none: the sample's own
    std::optional<world::Envelope> envelope;            // none: the sample's own
    double start_seconds = 0;           // from this moment of the sample ...
    double length_seconds = 0;          // ... for this long; 0: to its end
    float fade_in_seconds = 0;
    SoundGroup group = SoundGroup::effects;
    int importance = 0;                 // when all voices are taken the least important and quietest one ends first
    VoiceId after;                      // begins the moment that voice ends, without a gap (a queue)
    bool paused = false;                // waits for resume
};

struct StreamRequest {
    std::unique_ptr<world::SoundStream> source;
    float volume = 1;
    float pan = 0;
    float reverb = 0;
    SoundGroup group = SoundGroup::music;
    bool loops = false;
    bool paused = false;
    float fade_in_seconds = 0;
};

struct Listener {
    core::Vec3 position;
    core::Vec3 forward{1, 0, 0};
    core::Vec3 up{0, 0, 1};
    core::Vec3 velocity;
};

struct MixerSetup {
    int rate = 48000;                   // Hz, of what render() gives
    int voices = 256;                   // that can sound at once
};

struct MixerState {
    int voices = 0;                     // playing now
    int streams = 0;
    int streams_starved = 0;            // moments since the start when a stream had no data in time
    float peak = 0;                     // of the last block, before limiting
};

class Mixer {
public:
    static core::Result<std::unique_ptr<Mixer>> create(const MixerSetup &setup);
    ~Mixer();
    Mixer(const Mixer &) = delete;
    Mixer &operator=(const Mixer &) = delete;

    int rate() const;

    // Banks. A bank of a name that is loaded replaces it for new voices; voices of a removed bank end.
    BankId add_bank(world::SoundBank bank);
    void remove_bank(BankId bank);
    BankId find_bank(std::string_view name) const;                     // whatever the case of its letters
    const world::SoundBank *bank(BankId bank) const;                   // to look at until it is removed
    SampleId find_sample(BankId bank, std::string_view name) const;
    SampleId find_sample(std::string_view bank, std::string_view name) const;
    bool set_envelope(SampleId sample, const world::Envelope &envelope);
    bool set_defaults(SampleId sample, float volume, float pan, float pitch, float reverb);

    // Voices. An invalid id if the sample is unknown or everything playing is more important. Calls with an id that went stale do
    // nothing.
    VoiceId play(const PlayRequest &request);
    void stop(VoiceId voice, float fade_seconds = -1);                 // below 0: by the envelope's release; 0: at once
    void pause(VoiceId voice);
    void resume(VoiceId voice);
    bool is_playing(VoiceId voice) const;                              // it sounds, waits or is paused
    bool is_paused(VoiceId voice) const;
    double position_seconds(VoiceId voice) const;                      // of the sample; 0 for one that ended

    void set_volume(VoiceId voice, float volume, float over_seconds = 0);
    void set_pan(VoiceId voice, float pan);
    void set_direction(VoiceId voice, float angle);
    void set_place(VoiceId voice, const SoundPlace &place);
    void set_pitch(VoiceId voice, float pitch);
    void set_reverb_amount(VoiceId voice, float amount);
    void set_envelope(VoiceId voice, const world::Envelope &envelope);
    void leave_loop(VoiceId voice);                                    // plays on to the sample's end

    // Streams. A worker of the mixer reads ahead; the source is read by it alone.
    StreamId play(StreamRequest request);
    // Plays after `stream` without a gap; it takes that stream's volume, pan and group. Nothing waits: the same as play.
    StreamId queue_after(StreamId stream, std::unique_ptr<world::SoundStream> source);
    void stop(StreamId stream, float fade_seconds = 0);
    void pause(StreamId stream);
    void resume(StreamId stream);
    bool is_playing(StreamId stream) const;
    void set_volume(StreamId stream, float volume, float over_seconds = 0);
    void set_pan(StreamId stream, float pan);
    double position_seconds(StreamId stream) const;                    // heard so far: speech and movie pictures go by it

    // The whole mix.
    void set_listeners(std::span<const Listener> listeners);           // one a player; a placed voice goes by the nearest
    void set_reverb(const Reverb &reverb, float over_seconds = 0);
    void set_group_volume(SoundGroup group, float volume, float over_seconds = 0);
    void set_master_volume(float volume, float over_seconds = 0);
    void set_speakers(SpeakerMode mode);
    void pause_group(SoundGroup group, bool paused);                   // the game's pause
    void stop_all();                                                   // voices and streams, at once
    MixerState state() const;

    // The next stretch of the mix: interleaved left and right. Tests call it themselves, without a device.
    void render(std::span<float> stereo);

private:
    struct State;
    explicit Mixer(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

} // namespace audio
