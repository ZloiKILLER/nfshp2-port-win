// Audio Mode "5.1 Surround": which speakers a voice goes to, and which channels of a Windows output these speakers are. Nothing here knows the
// game or Windows, so it is tried without either.
//
// The game keeps for every voice the angle its sound comes from (hle_iop.cpp reads it as the game sends its sound commands). Each voice is
// placed by that angle between the two speakers it lies between, as loud altogether at every angle: the speakers of 5.1 stand at 30 degrees
// to the left and to the right, 110 behind; of 7.1 at 30, 90 and 150 (ITU-R BS.775, Dolby's 7.1). What comes from straight ahead is half in the
// centre speaker and half in the two beside it, so that neither the music nor the engine is left without the other. What has two channels of
// its own, the music and the films, stays in the left and the right one, and the police's speech is the centre's.
#pragma once
#include <cmath>

#include "ps2.h"

// 5.1 has one pair behind the two in front, and it is the side one here; 7.1 has both. (ksmedia.h has macros SPEAKER_SIDE_LEFT and so on.)
enum { SPEAKER_LEFT, SPEAKER_RIGHT, SPEAKER_CENTRE, SPEAKER_BASS, SPEAKER_SIDE_L, SPEAKER_SIDE_R, SPEAKER_BACK_L, SPEAKER_BACK_R, SPEAKERS };

struct SpeakerShare {
    float of[SPEAKERS] = {};
};

// which of them an output has; the left and the right one and a pair behind it has always
struct SpeakerSet {
    bool centre = false, both_pairs = false;
};
inline bool operator==(const SpeakerSet &a, const SpeakerSet &b) { return a.centre == b.centre && a.both_pairs == b.both_pairs; }
inline bool operator!=(const SpeakerSet &a, const SpeakerSet &b) { return !(a == b); }

// A voice from an angle: the game's units, 0x10000 round, 0 ahead, 0x4000 the right. The squares of the shares make 1. (The bass channel is not
// a direction's: spu2.cpp fills it.)
inline SpeakerShare speaker_share(u32 azimuth, const SpeakerSet &set)
{
    SpeakerShare s;
    const float quarter = 1.5707963f;
    float at = (float)(azimuth & 0xffff) * (360.0f / 65536.0f);
    const bool left = at > 180.0f;
    if (left) at = 360.0f - at;                     // 0 ahead .. 180 behind, on its side
    const int front = left ? SPEAKER_LEFT : SPEAKER_RIGHT, side = left ? SPEAKER_SIDE_L : SPEAKER_SIDE_R, back = left ? SPEAKER_BACK_L : SPEAKER_BACK_R;
    const auto between = [&](int from, int to, float first, float last) {
        const float part = (at - first) / (last - first) * quarter;
        s.of[from] = std::cos(part), s.of[to] = std::sin(part);
    };
    if (at < 30.0f) {
        const float middle = set.centre ? std::cos(at / 30.0f * quarter) * 0.70710678f : 0.0f;     // half of it straight ahead, nothing at 30
        const float rest = std::sqrt(1.0f - middle * middle), part = (at + 30.0f) / 60.0f * quarter;
        s.of[SPEAKER_CENTRE] = middle;
        s.of[front] = rest * std::sin(part);
        s.of[left ? SPEAKER_RIGHT : SPEAKER_LEFT] = rest * std::cos(part);
    } else if (!set.both_pairs) {
        if (at < 110.0f) between(front, side, 30.0f, 110.0f);
        else between(side, left ? SPEAKER_SIDE_R : SPEAKER_SIDE_L, 110.0f, 250.0f);
    } else {
        if (at < 90.0f) between(front, side, 30.0f, 90.0f);
        else if (at < 150.0f) between(side, back, 90.0f, 150.0f);
        else between(back, left ? SPEAKER_BACK_R : SPEAKER_BACK_L, 150.0f, 210.0f);
    }
    return s;
}

// one channel that belongs to the middle of the picture: the police's speech
inline SpeakerShare speaker_middle(const SpeakerSet &set)
{
    SpeakerShare s;
    if (set.centre) s.of[SPEAKER_CENTRE] = 1.0f;
    else s.of[SPEAKER_LEFT] = s.of[SPEAKER_RIGHT] = 0.70710678f;
    return s;
}

// one of a pair of channels, by its volumes in them (0 and up)
inline SpeakerShare speaker_pair(float left, float right)
{
    SpeakerShare s;
    const float loud = std::sqrt(left * left + right * right);
    if (loud > 0) s.of[SPEAKER_LEFT] = left / loud, s.of[SPEAKER_RIGHT] = right / loud;
    return s;
}

// ---- an output of Windows with more than two speakers ------------------------------------------------------------------------
// The channels lie in the order of the mask's bits (ksmedia.h, SPEAKER_*): 1 front left, 2 front right, 4 centre, 8 the bass, 10 and 20 back left
// and right, 200 and 400 side left and right. 5.1 is 3F (back) or 60F (side), 7.1 is 63F and has both pairs.
struct SpeakerLayout {
    int channels = 0;
    u32 mask = 0;
    SpeakerSet set;
    bool bass = false;
    signed char from[32] = {};                      // a channel's speaker, -1 silent
};

// false: no surround on it (no pair in front, or no pair behind)
inline bool speaker_layout(int channels, u32 mask, SpeakerLayout &out)
{
    if (channels < 4 || channels > 32) return false;
    if (!mask) mask = channels == 4 ? 0x33 : channels == 6 ? 0x3F : channels == 8 ? 0x63F : 0;
    const bool back = (mask & 0x30) == 0x30, side = (mask & 0x600) == 0x600;
    if ((mask & 3) != 3 || (!back && !side)) return false;
    out = {};
    out.channels = channels;
    out.mask = mask;
    for (int n = 0; n < channels; n++) out.from[n] = -1;
    out.set.both_pairs = back && side;
    int n = 0;
    for (int bit = 0; bit < 32 && n < channels; bit++) {
        const u32 b = 1u << bit;
        if (!(mask & b)) continue;
        const int speaker = b == 1 ? SPEAKER_LEFT : b == 2 ? SPEAKER_RIGHT : b == 4 ? SPEAKER_CENTRE : b == 8 ? SPEAKER_BASS
                            : side && b == 0x200 ? SPEAKER_SIDE_L : side && b == 0x400 ? SPEAKER_SIDE_R
                            : back && b == 0x10 ? (side ? SPEAKER_BACK_L : SPEAKER_SIDE_L)
                            : back && b == 0x20 ? (side ? SPEAKER_BACK_R : SPEAKER_SIDE_R) : -1;
        out.from[n] = (signed char)speaker;
        if (speaker == SPEAKER_CENTRE) out.set.centre = true;
        if (speaker == SPEAKER_BASS) out.bass = true;
        n++;
    }
    return true;
}

// `round`: SPEAKERS samples a frame; `out`: layout.channels samples a frame
inline void speaker_spread(const SpeakerLayout &layout, const s16 *round, s16 *out, int frames)
{
    for (int f = 0; f < frames; f++, round += SPEAKERS, out += layout.channels)
        for (int n = 0; n < layout.channels; n++) out[n] = layout.from[n] < 0 ? (s16)0 : round[layout.from[n]];
}
