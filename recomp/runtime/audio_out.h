// Host audio output (platform layer). The backend pulls 48 kHz s16 frames from the callback on its own thread, stereo or, where the game's
// Audio Mode and Windows' output are both for it, the speakers round the player (speakers.h). Windows: audio_wasapi.cpp.
#pragma once
#include "ps2.h"
#include "speakers.h"

static const int AUDIO_RATE = 48000;

// `stereo`: two samples a frame, always filled; `round`: SPEAKERS samples a frame, or null; `set`: which of them the output has
typedef void (*AudioPull)(s16 *stereo, s16 *round, const SpeakerSet &set, int frames);

// `surround`: whether the speakers round the player are wanted now; asked all the time. False when nothing will ask for samples (no output, and none is
// waited for): the caller keeps the time itself
bool audio_out_start(AudioPull pull, bool (*surround)());

// A second output: a gamepad's own speaker. A DualSense and a DualShock 4 on a cable are sound devices of Windows as well as
// gamepads; the render endpoint that belongs to the same device as the gamepad's HID interface (`hid_path`, as SDL gives it) is
// opened and fed mono 48 kHz frames from `pull`, to the right channel alone (`right_only`: a DualSense, whose speaker is told to
// play that channel) or to both. An empty path closes it. audio_radio_open: an endpoint is open and playing now.
#include <string>
typedef void (*RadioPull)(s16 *mono, int frames);
void audio_radio_target(const std::string &hid_path, bool right_only, RadioPull pull);
bool audio_radio_open();
