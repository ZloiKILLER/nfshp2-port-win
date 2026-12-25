// The sound device: it asks for the next stretch of sound whenever it needs one. Follows the system's default device when that changes.
#pragma once
#include <functional>
#include <memory>
#include <span>

#include "core/result.h"

namespace platform {

struct AudioOutputSetup {
    int rate = 48000;                                   // Hz; the device is given this rate whatever it runs at
    double latency_seconds = 0.03;                      // wished for
    std::function<void(std::span<float> stereo)> fill;  // on the device's thread: interleaved left and right, -1..1
};

class AudioOutput {
public:
    static core::Result<std::unique_ptr<AudioOutput>> open(AudioOutputSetup setup);
    virtual ~AudioOutput() = default;                   // no call of fill after it
    virtual double latency_seconds() const = 0;         // from fill to the ear, as the system says
};

} // namespace platform
