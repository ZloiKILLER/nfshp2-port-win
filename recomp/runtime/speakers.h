// Audio Mode "5.1 Dolby Pro Logic II": which speakers a voice goes to, and which channels of a Windows output these speakers are. Nothing here
// knows the game or Windows, so it is tried without either.
//
// The game makes two channels for a receiver with a Pro Logic II decoder. In its mode 2 a sound behind the camera has one of its two volumes the
// other way round (GetVolumesFromAzimuth, src/Psx2/bSound/src/bDriverPS2.cpp); the decoder finds such sounds in the mix and sends them back.
// Here nothing has to be found: every voice still has its own two volumes when it is mixed, so each is sent where the decoder would put it were
// it alone. No delay, no sound pulling another after it, and the music's two voices stay left and right.
#pragma once
#include <cmath>

#include "ps2.h"

enum { SPEAKER_LEFT, SPEAKER_RIGHT, SPEAKER_CENTRE, SPEAKER_REAR_LEFT, SPEAKER_REAR_RIGHT, SPEAKERS };

struct SpeakerShare {
    float of[SPEAKERS];
};

// A voice by its two volumes' sizes, 0..1 each: one whole, spread with its loudness kept. The decoder's circle: from the left speaker over the
// centre to the right one with both volumes the same way, and from the left over the rear left, the rear right to the right with one of them
// turned. Its rear left is the pair 0.8165 to -0.5774. Without a centre speaker the two in front keep the volumes as they are.
inline SpeakerShare speaker_share(float left, float right, bool behind, bool centre)
{
    SpeakerShare s = {};
    const float loud = std::sqrt(left * left + right * right);
    if (loud <= 0) return s;
    if (!behind && !centre) {
        s.of[SPEAKER_LEFT] = left, s.of[SPEAKER_RIGHT] = right;
        return s;
    }
    const float quarter = 1.5707963f, at = std::atan2(right, left);         // 0 all left, a quarter turn all right
    const float rear_left = std::atan2(0.5774f, 0.8165f), rear_right = quarter - rear_left;
    int from, to;
    float part;
    if (!behind) {
        const bool first = at < quarter / 2;
        from = first ? SPEAKER_LEFT : SPEAKER_CENTRE, to = first ? SPEAKER_CENTRE : SPEAKER_RIGHT;
        part = (first ? at : at - quarter / 2) / (quarter / 2);
    } else if (at < rear_left) {
        from = SPEAKER_LEFT, to = SPEAKER_REAR_LEFT, part = at / rear_left;
    } else if (at < rear_right) {
        from = SPEAKER_REAR_LEFT, to = SPEAKER_REAR_RIGHT, part = (at - rear_left) / (rear_right - rear_left);
    } else {
        from = SPEAKER_REAR_RIGHT, to = SPEAKER_RIGHT, part = (at - rear_right) / (quarter - rear_right);
    }
    s.of[from] = loud * std::cos(part * quarter);
    s.of[to] = loud * std::sin(part * quarter);
    return s;
}

// ---- an output of Windows with more than two speakers ------------------------------------------------------------------------
// The channels lie in the order of the mask's bits (ksmedia.h, SPEAKER_*): 1 front left, 2 front right, 4 centre, 8 the bass, 10 and 20 back left
// and right, 200 and 400 side left and right. 5.1 is 3F (back) or 60F (side), 7.1 is 63F and has both pairs: the rear sounds are in both. The
// bass channel stays silent: Pro Logic II has none, and the receiver or Windows gives the bass to whom they are told.
struct SpeakerLayout {
    int channels = 0;
    u32 mask = 0;
    bool centre = false;
    signed char from[32] = {};                      // a channel's speaker of the five, -1 silent
    float gain[32] = {};
};

// false: not one for the five (no pair in front, or no pair behind)
inline bool speaker_layout(int channels, u32 mask, SpeakerLayout &out)
{
    if (channels < 4 || channels > 32) return false;
    if (!mask) mask = channels == 4 ? 0x33 : channels == 6 ? 0x3F : channels == 8 ? 0x63F : 0;
    const bool back = (mask & 0x30) == 0x30, side = (mask & 0x600) == 0x600;
    if ((mask & 3) != 3 || (!back && !side)) return false;
    out = {};
    out.channels = channels;
    out.mask = mask;
    out.centre = (mask & 4) != 0;
    for (int n = 0; n < channels; n++) out.from[n] = -1;
    const float rear = back && side ? 0.70710678f : 1.0f;
    int n = 0;
    for (int bit = 0; bit < 32 && n < channels; bit++) {
        const u32 b = 1u << bit;
        if (!(mask & b)) continue;
        const int speaker = b == 1 ? SPEAKER_LEFT : b == 2 ? SPEAKER_RIGHT : b == 4 ? SPEAKER_CENTRE
                            : (back && b == 0x10) || (side && b == 0x200) ? SPEAKER_REAR_LEFT
                            : (back && b == 0x20) || (side && b == 0x400) ? SPEAKER_REAR_RIGHT : -1;
        out.from[n] = (signed char)speaker;
        out.gain[n] = speaker >= SPEAKER_REAR_LEFT ? rear : 1.0f;
        n++;
    }
    return true;
}

// `five`: SPEAKERS samples a frame; `out`: layout.channels samples a frame
inline void speaker_spread(const SpeakerLayout &layout, const s16 *five, s16 *out, int frames)
{
    for (int f = 0; f < frames; f++, five += SPEAKERS, out += layout.channels)
        for (int n = 0; n < layout.channels; n++) out[n] = layout.from[n] < 0 ? (s16)0 : (s16)((float)five[layout.from[n]] * layout.gain[n]);
}
