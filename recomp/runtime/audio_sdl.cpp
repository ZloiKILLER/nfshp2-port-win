// audio_out.h on Android (work/android/2026-12-16-android-part1-plan.md, Task 7): SDL's audio stream (AAudio or OpenSL ES under it),
// 48 kHz stereo s16, fed by a thread of its own as WASAPI is on Windows (audio_wasapi.cpp): the stream is kept at most 40 ms full, the
// pull called for what it takes. While the stream takes nothing (the app behind another: SDL pauses its device) the sound chip goes
// on by the clock, 480 frames every 10 ms into nothing, as audio_wasapi.cpp does with no output: the game's sound never waits on it.
// The DualSense's speaker is not on Android (the user, 2026-12-16): the radio's two functions answer "none".
#include "audio_out.h"
#include "cores.h"
#include "phase.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cstdio>
#include <thread>

static const int kMostQueued = AUDIO_RATE * 4 / 100 * 4;      // 40 ms of frames, in bytes (2 channels x 2 bytes)

bool audio_out_start(AudioPull pull, bool (*)())      // (stereo alone here)
{
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "audio: SDL's sound did not start: %s\n", SDL_GetError());
        return false;
    }
    const SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, AUDIO_RATE};
    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!stream) {
        fprintf(stderr, "audio: no sound output: %s\n", SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(stream);
    std::thread([pull, stream] {
        phase_thread("audio out");
        cores_thread(CORE_SOUND);
        static s16 buf[480 * 2];
        auto stuck_since = std::chrono::steady_clock::now();
        int was_queued = -1;
        auto next = std::chrono::steady_clock::now();
        bool idle = false;
        for (;;) {
            const int queued = SDL_GetAudioStreamQueued(stream);
            const auto now = std::chrono::steady_clock::now();
            // stuck: the queue has not moved for 100 ms (whatever it holds: a device paused with a little in it takes nothing either)
            if (queued != was_queued) {
                if (idle) {
                    idle = false;
                    fprintf(stderr, "audio: the output takes the sound again\n");
                }
                stuck_since = now, was_queued = queued;
            }
            if (!idle && now - stuck_since > std::chrono::milliseconds(100)) {
                idle = true;            // the stream takes nothing: the clock drives the sound chip
                next = now;
                fprintf(stderr, "audio: the output takes nothing (the app behind?): the sound goes on by the clock\n");
            }
            if (idle) {
                next += std::chrono::milliseconds(10);
                if (next > now) std::this_thread::sleep_until(next);
                else if (now - next > std::chrono::milliseconds(100)) next = now;
                pull(buf, nullptr, false, 480);
                continue;
            }
            if (queued < kMostQueued) {
                const int frames = (kMostQueued - queued) / 4 >= 480 ? 480 : (kMostQueued - queued) / 4;
                if (frames >= 48) {
                    pull(buf, nullptr, false, frames);
                    SDL_PutAudioStreamData(stream, buf, frames * 4);
                    continue;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }).detach();
    fprintf(stderr, "audio: SDL %s open (%d frames buffer)\n", SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?", kMostQueued / 4);
    return true;
}

void audio_radio_target(const std::string &, bool, RadioPull) {}
bool audio_radio_open() { return false; }
